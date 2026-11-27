#define FUSE_USE_VERSION 31

#include <errno.h>
#include <fcntl.h>
#include <fuse3/fuse.h>
#include <limits.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MAX_FILE_SIZE (8 * 1024 * 1024)
#define MAX_NAME_LEN 255

static sqlite3 *g_db = NULL;

struct NodeInfo {
  sqlite3_int64 id;
  bool is_dir;
  mode_t mode;
  off_t size;
  time_t atime;
  time_t mtime;
  time_t ctime;
};

static int exec_sql(const char *sql) {
  char *err = NULL;
  int rc = sqlite3_exec(g_db, sql, NULL, NULL, &err);
  if (rc != SQLITE_OK) {
    fprintf(stderr, "sqlite error: %s (sql: %s)\n", err ? err : "unknown", sql);
    sqlite3_free(err);
    return -EIO;
  }
  return 0;
}

/* инициализация таблиц и настроек sqlite при запуске демона */
static int init_database(const char *db_path) {
  if (sqlite3_open(db_path, &g_db) != SQLITE_OK) {
    fprintf(stderr, "cannot open database %s: %s\n", db_path,
            sqlite3_errmsg(g_db));
    return -1;
  }

  /* включаем внешние ключи, wal-журнал, полную синхронизацию и таймаут */
  if (exec_sql("PRAGMA foreign_keys = ON;") != 0 ||
      exec_sql("PRAGMA journal_mode = WAL;") != 0 ||
      exec_sql("PRAGMA synchronous = FULL;") != 0 ||
      exec_sql("PRAGMA busy_timeout = 5000;") != 0) {
    return -1;
  }

  const char *schema_sql =
      "CREATE TABLE IF NOT EXISTS nodes ("
      "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "  parent_id INTEGER REFERENCES nodes(id) ON DELETE RESTRICT,"
      "  name TEXT NOT NULL,"
      "  kind TEXT NOT NULL CHECK (kind IN ('file', 'dir')),"
      "  mode INTEGER NOT NULL,"
      "  size INTEGER NOT NULL DEFAULT 0 CHECK (size >= 0),"
      "  data BLOB,"
      "  atime INTEGER NOT NULL,"
      "  mtime INTEGER NOT NULL,"
      "  ctime INTEGER NOT NULL,"
      "  UNIQUE(parent_id, name)"
      ");"
      "CREATE INDEX IF NOT EXISTS idx_nodes_parent ON nodes(parent_id);"
      "INSERT OR IGNORE INTO nodes "
      "(id, parent_id, name, kind, mode, size, data, atime, mtime, ctime) "
      "VALUES (1, NULL, '/', 'dir', 16877, 0, NULL, "
      "strftime('%s', 'now'), strftime('%s', 'now'), strftime('%s', 'now'));";

  if (exec_sql(schema_sql) != 0) {
    return -1;
  }

  return 0;
}

/* пошаговый поиск узла в таблице nodes по пути от корня */
static int resolve_path(const char *path, struct NodeInfo *out) {
  if (!path || path[0] != '/') {
    return -EINVAL;
  }

  sqlite3_stmt *stmt = NULL;
  const char *root_sql =
      "SELECT id, kind, mode, size, atime, mtime, ctime FROM nodes WHERE id = 1;";

  if (sqlite3_prepare_v2(g_db, root_sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  if (sqlite3_step(stmt) != SQLITE_ROW) {
    sqlite3_finalize(stmt);
    return -ENOENT;
  }

  struct NodeInfo curr;
  curr.id = sqlite3_column_int64(stmt, 0);
  curr.is_dir = (strcmp((const char *)sqlite3_column_text(stmt, 1), "dir") == 0);
  curr.mode = (mode_t)sqlite3_column_int(stmt, 2);
  curr.size = (off_t)sqlite3_column_int64(stmt, 3);
  curr.atime = (time_t)sqlite3_column_int64(stmt, 4);
  curr.mtime = (time_t)sqlite3_column_int64(stmt, 5);
  curr.ctime = (time_t)sqlite3_column_int64(stmt, 6);
  sqlite3_finalize(stmt);

  if (strcmp(path, "/") == 0) {
    if (out) {
      *out = curr;
    }
    return 0;
  }

  char *path_copy = strdup(path);
  if (!path_copy) {
    return -ENOMEM;
  }

  const char *step_sql =
      "SELECT id, kind, mode, size, atime, mtime, ctime "
      "FROM nodes WHERE parent_id = ? AND name = ?;";

  char *saveptr = NULL;
  char *token = strtok_r(path_copy, "/", &saveptr);

  while (token != NULL) {
    if (!curr.is_dir) {
      free(path_copy);
      return -ENOTDIR;
    }

    if (sqlite3_prepare_v2(g_db, step_sql, -1, &stmt, NULL) != SQLITE_OK) {
      free(path_copy);
      return -EIO;
    }

    sqlite3_bind_int64(stmt, 1, curr.id);
    sqlite3_bind_text(stmt, 2, token, -1, SQLITE_STATIC);

    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
      sqlite3_finalize(stmt);
      free(path_copy);
      return (rc == SQLITE_DONE) ? -ENOENT : -EIO;
    }

    curr.id = sqlite3_column_int64(stmt, 0);
    curr.is_dir = (strcmp((const char *)sqlite3_column_text(stmt, 1), "dir") == 0);
    curr.mode = (mode_t)sqlite3_column_int(stmt, 2);
    curr.size = (off_t)sqlite3_column_int64(stmt, 3);
    curr.atime = (time_t)sqlite3_column_int64(stmt, 4);
    curr.mtime = (time_t)sqlite3_column_int64(stmt, 5);
    curr.ctime = (time_t)sqlite3_column_int64(stmt, 6);
    sqlite3_finalize(stmt);

    token = strtok_r(NULL, "/", &saveptr);
  }

  free(path_copy);
  if (out) {
    *out = curr;
  }
  return 0;
}

/* разделение пути на путь родительского каталога и имя конечного элемента */
static int split_parent_name(const char *path, char **parent_out, char **name_out) {
  if (!path || path[0] != '/' || strcmp(path, "/") == 0) {
    return -EINVAL;
  }

  const char *last_slash = strrchr(path, '/');
  if (!last_slash || *(last_slash + 1) == '\0') {
    return -EINVAL;
  }

  size_t name_len = strlen(last_slash + 1);
  if (name_len > MAX_NAME_LEN) {
    return -ENAMETOOLONG;
  }

  char *name = strdup(last_slash + 1);
  char *parent = NULL;

  if (last_slash == path) {
    parent = strdup("/");
  } else {
    size_t parent_len = (size_t)(last_slash - path);
    parent = malloc(parent_len + 1);
    if (parent) {
      memcpy(parent, path, parent_len);
      parent[parent_len] = '\0';
    }
  }

  if (!name || !parent) {
    free(name);
    free(parent);
    return -ENOMEM;
  }

  *parent_out = parent;
  *name_out = name;
  return 0;
}

/* получение атрибутов файла или каталога (stat, ls) */
static int fs_getattr(const char *path, struct stat *stbuf,
                      struct fuse_file_info *fi) {
  (void)fi;
  memset(stbuf, 0, sizeof(struct stat));

  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }

  stbuf->st_ino = (ino_t)info.id;
  stbuf->st_mode = info.mode;
  stbuf->st_nlink = info.is_dir ? 2 : 1;
  stbuf->st_uid = getuid();
  stbuf->st_gid = getgid();
  stbuf->st_size = info.is_dir ? 0 : info.size;
  stbuf->st_atime = info.atime;
  stbuf->st_mtime = info.mtime;
  stbuf->st_ctime = info.ctime;
  return 0;
}

/* чтение списка записей каталога (ls) */
static int fs_readdir(const char *path, void *buf, fuse_fill_dir_t filler,
                      off_t offset, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags) {
  (void)offset;
  (void)fi;
  (void)flags;

  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (!info.is_dir) {
    return -ENOTDIR;
  }

  filler(buf, ".", NULL, 0, 0);
  filler(buf, "..", NULL, 0, 0);

  sqlite3_stmt *stmt = NULL;
  const char *sql = "SELECT name FROM nodes WHERE parent_id = ? ORDER BY name;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    const char *name = (const char *)sqlite3_column_text(stmt, 0);
    if (name) {
      filler(buf, name, NULL, 0, 0);
    }
  }

  sqlite3_finalize(stmt);
  return 0;
}

/* создание нового каталога (mkdir) */
static int fs_mkdir(const char *path, mode_t mode) {
  char *parent_path = NULL;
  char *name = NULL;
  int rc = split_parent_name(path, &parent_path, &name);
  if (rc != 0) {
    return rc;
  }

  struct NodeInfo parent;
  rc = resolve_path(parent_path, &parent);
  free(parent_path);
  if (rc != 0) {
    free(name);
    return rc;
  }
  if (!parent.is_dir) {
    free(name);
    return -ENOTDIR;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sql =
      "INSERT INTO nodes (parent_id, name, kind, mode, size, data, atime, mtime, ctime) "
      "VALUES (?, ?, 'dir', ?, 0, NULL, ?, ?, ?);";

  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    free(name);
    return -EIO;
  }

  time_t now = time(NULL);
  mode_t dir_mode = S_IFDIR | (mode & 07777);

  sqlite3_bind_int64(stmt, 1, parent.id);
  sqlite3_bind_text(stmt, 2, name, -1, SQLITE_STATIC);
  sqlite3_bind_int(stmt, 3, (int)dir_mode);
  sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 5, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 6, (sqlite3_int64)now);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  free(name);

  if (step_rc != SQLITE_DONE) {
    if (step_rc == SQLITE_CONSTRAINT) {
      return -EEXIST;
    }
    return -EIO;
  }
  return 0;
}

/* удаление пустого каталога (rmdir) */
static int fs_rmdir(const char *path) {
  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.id == 1) {
    return -EBUSY;
  }
  if (!info.is_dir) {
    return -ENOTDIR;
  }

  if (exec_sql("BEGIN IMMEDIATE;") != 0) {
    return -EIO;
  }

  sqlite3_stmt *stmt = NULL;
  const char *count_sql = "SELECT COUNT(*) FROM nodes WHERE parent_id = ?;";
  if (sqlite3_prepare_v2(g_db, count_sql, -1, &stmt, NULL) != SQLITE_OK) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  sqlite3_int64 children = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    children = sqlite3_column_int64(stmt, 0);
  }
  sqlite3_finalize(stmt);

  if (children > 0) {
    exec_sql("ROLLBACK;");
    return -ENOTEMPTY;
  }

  const char *del_sql = "DELETE FROM nodes WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, del_sql, -1, &stmt, NULL) != SQLITE_OK) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);

  if (step_rc != SQLITE_DONE) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  exec_sql("COMMIT;");
  return 0;
}

/* создание нового пустого файла (touch, > newfile) */
static int fs_create(const char *path, mode_t mode, struct fuse_file_info *fi) {
  (void)fi;
  char *parent_path = NULL;
  char *name = NULL;
  int rc = split_parent_name(path, &parent_path, &name);
  if (rc != 0) {
    return rc;
  }

  struct NodeInfo parent;
  rc = resolve_path(parent_path, &parent);
  free(parent_path);
  if (rc != 0) {
    free(name);
    return rc;
  }
  if (!parent.is_dir) {
    free(name);
    return -ENOTDIR;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sql =
      "INSERT INTO nodes (parent_id, name, kind, mode, size, data, atime, mtime, ctime) "
      "VALUES (?, ?, 'file', ?, 0, NULL, ?, ?, ?);";

  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    free(name);
    return -EIO;
  }

  time_t now = time(NULL);
  mode_t file_mode = S_IFREG | (mode & 07777);

  sqlite3_bind_int64(stmt, 1, parent.id);
  sqlite3_bind_text(stmt, 2, name, -1, SQLITE_STATIC);
  sqlite3_bind_int(stmt, 3, (int)file_mode);
  sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 5, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 6, (sqlite3_int64)now);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  free(name);

  if (step_rc != SQLITE_DONE) {
    if (step_rc == SQLITE_CONSTRAINT) {
      return -EEXIST;
    }
    return -EIO;
  }
  return 0;
}

/* изменение длины файла с заполнением нулями при расширении (truncate, O_TRUNC) */
static int fs_truncate(const char *path, off_t size,
                       struct fuse_file_info *fi) {
  (void)fi;
  if (size < 0) {
    return -EINVAL;
  }
  if ((uint64_t)size > MAX_FILE_SIZE) {
    return -EFBIG;
  }

  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.is_dir) {
    return -EISDIR;
  }

  if (exec_sql("BEGIN IMMEDIATE;") != 0) {
    return -EIO;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sel_sql = "SELECT size, data FROM nodes WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sel_sql, -1, &stmt, NULL) != SQLITE_OK) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  if (sqlite3_step(stmt) != SQLITE_ROW) {
    sqlite3_finalize(stmt);
    exec_sql("ROLLBACK;");
    return -ENOENT;
  }

  size_t old_size = (size_t)sqlite3_column_int64(stmt, 0);
  const void *old_blob = sqlite3_column_blob(stmt, 1);
  size_t target_size = (size_t)size;

  uint8_t *new_buf = NULL;
  if (target_size > 0) {
    new_buf = calloc(1, target_size);
    if (!new_buf) {
      sqlite3_finalize(stmt);
      exec_sql("ROLLBACK;");
      return -ENOMEM;
    }
    if (old_blob && old_size > 0) {
      size_t copy_len = (old_size < target_size) ? old_size : target_size;
      memcpy(new_buf, old_blob, copy_len);
    }
  }
  sqlite3_finalize(stmt);

  const char *upd_sql =
      "UPDATE nodes SET data = ?, size = ?, mtime = ? WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, upd_sql, -1, &stmt, NULL) != SQLITE_OK) {
    free(new_buf);
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  time_t now = time(NULL);
  if (target_size == 0) {
    sqlite3_bind_null(stmt, 1);
  } else {
    sqlite3_bind_blob(stmt, 1, new_buf, (int)target_size, SQLITE_TRANSIENT);
  }
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)target_size);
  sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 4, info.id);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  free(new_buf);

  if (step_rc != SQLITE_DONE) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  exec_sql("COMMIT;");
  return 0;
}

/* открытие существующего файла и проверка флага O_TRUNC */
static int fs_open(const char *path, struct fuse_file_info *fi) {
  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.is_dir) {
    return -EISDIR;
  }

  if (fi && (fi->flags & O_TRUNC)) {
    return fs_truncate(path, 0, fi);
  }
  return 0;
}

/* чтение диапазона байтов [offset, offset + size) из blob */
static int fs_read(const char *path, char *buf, size_t size, off_t offset,
                   struct fuse_file_info *fi) {
  (void)fi;
  if (offset < 0) {
    return -EINVAL;
  }

  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.is_dir) {
    return -EISDIR;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sql = "SELECT size, data FROM nodes WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  if (sqlite3_step(stmt) != SQLITE_ROW) {
    sqlite3_finalize(stmt);
    return -ENOENT;
  }

  size_t file_size = (size_t)sqlite3_column_int64(stmt, 0);
  const void *blob = sqlite3_column_blob(stmt, 1);
  size_t off = (size_t)offset;

  /* чтение на границе или за концом файла возвращает 0 (eof) */
  if (off >= file_size || size == 0) {
    sqlite3_finalize(stmt);
    return 0;
  }

  size_t avail = file_size - off;
  size_t to_read = (size < avail) ? size : avail;
  if (blob && to_read > 0) {
    memcpy(buf, (const char *)blob + off, to_read);
  }

  sqlite3_finalize(stmt);
  return (int)to_read;
}

/* атомарная запись байтов по смещению в рамках одной транзакции */
static int fs_write(const char *path, const char *buf, size_t size,
                    off_t offset, struct fuse_file_info *fi) {
  (void)fi;
  if (offset < 0) {
    return -EINVAL;
  }

  size_t off = (size_t)offset;
  if (size > SIZE_MAX - off) {
    return -EOVERFLOW;
  }

  size_t end_pos = off + size;
  if (end_pos > MAX_FILE_SIZE) {
    return -EFBIG;
  }

  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.is_dir) {
    return -EISDIR;
  }

  if (exec_sql("BEGIN IMMEDIATE;") != 0) {
    return -EIO;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sel_sql = "SELECT size, data FROM nodes WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sel_sql, -1, &stmt, NULL) != SQLITE_OK) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  if (sqlite3_step(stmt) != SQLITE_ROW) {
    sqlite3_finalize(stmt);
    exec_sql("ROLLBACK;");
    return -ENOENT;
  }

  size_t old_size = (size_t)sqlite3_column_int64(stmt, 0);
  const void *old_blob = sqlite3_column_blob(stmt, 1);
  size_t new_size = (end_pos > old_size) ? end_pos : old_size;

  uint8_t *new_buf = NULL;
  if (new_size > 0) {
    /* calloc заполняет весь буфер нулями, закрывая возможный разрыв до offset */
    new_buf = calloc(1, new_size);
    if (!new_buf) {
      sqlite3_finalize(stmt);
      exec_sql("ROLLBACK;");
      return -ENOMEM;
    }
    if (old_blob && old_size > 0) {
      memcpy(new_buf, old_blob, old_size);
    }
    if (size > 0) {
      memcpy(new_buf + off, buf, size);
    }
  }
  sqlite3_finalize(stmt);

  const char *upd_sql =
      "UPDATE nodes SET data = ?, size = ?, mtime = ? WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, upd_sql, -1, &stmt, NULL) != SQLITE_OK) {
    free(new_buf);
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  time_t now = time(NULL);
  if (new_size == 0) {
    sqlite3_bind_null(stmt, 1);
  } else {
    sqlite3_bind_blob(stmt, 1, new_buf, (int)new_size, SQLITE_TRANSIENT);
  }
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)new_size);
  sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now);
  sqlite3_bind_int64(stmt, 4, info.id);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  free(new_buf);

  if (step_rc != SQLITE_DONE) {
    exec_sql("ROLLBACK;");
    return -EIO;
  }

  exec_sql("COMMIT;");
  return (int)size;
}

/* удаление файла (rm) */
static int fs_unlink(const char *path) {
  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }
  if (info.is_dir) {
    return -EISDIR;
  }

  sqlite3_stmt *stmt = NULL;
  const char *sql = "DELETE FROM nodes WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, info.id);
  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);

  return (step_rc == SQLITE_DONE) ? 0 : -EIO;
}

/* обновление временных меток (touch) */
static int fs_utimens(const char *path, const struct timespec tv[2],
                      struct fuse_file_info *fi) {
  (void)fi;
  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }

  time_t now = time(NULL);
  time_t new_atime = info.atime;
  time_t new_mtime = info.mtime;

  if (!tv) {
    new_atime = now;
    new_mtime = now;
  } else {
    if (tv[0].tv_nsec == UTIME_NOW) {
      new_atime = now;
    } else if (tv[0].tv_nsec != UTIME_OMIT) {
      new_atime = tv[0].tv_sec;
    }
    if (tv[1].tv_nsec == UTIME_NOW) {
      new_mtime = now;
    } else if (tv[1].tv_nsec != UTIME_OMIT) {
      new_mtime = tv[1].tv_sec;
    }
  }

  sqlite3_stmt *stmt = NULL;
  const char *sql = "UPDATE nodes SET atime = ?, mtime = ? WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  sqlite3_bind_int64(stmt, 1, (sqlite3_int64)new_atime);
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)new_mtime);
  sqlite3_bind_int64(stmt, 3, info.id);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return (step_rc == SQLITE_DONE) ? 0 : -EIO;
}

/* изменение прав доступа (chmod) */
static int fs_chmod(const char *path, mode_t mode, struct fuse_file_info *fi) {
  (void)fi;
  struct NodeInfo info;
  int rc = resolve_path(path, &info);
  if (rc != 0) {
    return rc;
  }

  mode_t type_bits = info.is_dir ? S_IFDIR : S_IFREG;
  mode_t new_mode = type_bits | (mode & 07777);

  sqlite3_stmt *stmt = NULL;
  const char *sql = "UPDATE nodes SET mode = ?, ctime = ? WHERE id = ?;";
  if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
    return -EIO;
  }

  sqlite3_bind_int(stmt, 1, (int)new_mode);
  sqlite3_bind_int64(stmt, 2, (sqlite3_int64)time(NULL));
  sqlite3_bind_int64(stmt, 3, info.id);

  int step_rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return (step_rc == SQLITE_DONE) ? 0 : -EIO;
}

static void fs_destroy(void *private_data) {
  (void)private_data;
  if (g_db) {
    sqlite3_close(g_db);
    g_db = NULL;
  }
}

static const struct fuse_operations fs_oper = {
    .getattr = fs_getattr,
    .readdir = fs_readdir,
    .mkdir = fs_mkdir,
    .rmdir = fs_rmdir,
    .create = fs_create,
    .open = fs_open,
    .read = fs_read,
    .write = fs_write,
    .truncate = fs_truncate,
    .unlink = fs_unlink,
    .utimens = fs_utimens,
    .chmod = fs_chmod,
    .destroy = fs_destroy,
};

int main(int argc, char *argv[]) {
  const char *raw_db_path = "sqlitefs.db";
  char **fuse_argv = malloc(sizeof(char *) * (size_t)argc);
  if (!fuse_argv) {
    perror("malloc");
    return 1;
  }

  /* извлекаем опцию --db=<путь>, остальные аргументы передаем в fuse_main */
  int fuse_argc = 0;
  fuse_argv[fuse_argc++] = argv[0];

  for (int i = 1; i < argc; i++) {
    if (strncmp(argv[i], "--db=", 5) == 0) {
      raw_db_path = argv[i] + 5;
    } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
      raw_db_path = argv[++i];
    } else {
      fuse_argv[fuse_argc++] = argv[i];
    }
  }

  /* преобразуем путь к базе в абсолютный до запуска fuse */
  char abs_db_path[PATH_MAX];
  if (raw_db_path[0] == '/') {
    snprintf(abs_db_path, sizeof(abs_db_path), "%s", raw_db_path);
  } else {
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) {
      perror("getcwd");
      free(fuse_argv);
      return 1;
    }
    int n = snprintf(abs_db_path, sizeof(abs_db_path), "%s/%s", cwd, raw_db_path);
    if (n < 0 || (size_t)n >= sizeof(abs_db_path)) {
      fprintf(stderr, "Database path is too long\n");
      free(fuse_argv);
      return 1;
    }
  }

  if (init_database(abs_db_path) != 0) {
    free(fuse_argv);
    return 1;
  }

  int ret = fuse_main(fuse_argc, fuse_argv, &fs_oper, NULL);
  free(fuse_argv);
  return ret;
}