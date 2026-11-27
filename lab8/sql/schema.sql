-- включаем проверку внешних ключей и режим журнала wal
PRAGMA foreign_keys = ON; -- заставляет проверять, что парент айди существует
PRAGMA journal_mode = WAL;
PRAGMA synchronous = FULL;
PRAGMA busy_timeout = 5000;

-- таблица узлов файловой системы (файлы и каталоги)
CREATE TABLE IF NOT EXISTS nodes (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    parent_id INTEGER REFERENCES nodes(id) ON DELETE RESTRICT, -- не даст удалить каталог, пока есть дочерние файлы
    name TEXT NOT NULL,
    kind TEXT NOT NULL CHECK (kind IN ('file', 'dir')),
    mode INTEGER NOT NULL,
    size INTEGER NOT NULL DEFAULT 0 CHECK (size >= 0),
    data BLOB,
    atime INTEGER NOT NULL,
    mtime INTEGER NOT NULL,
    ctime INTEGER NOT NULL,
    UNIQUE(parent_id, name)
);

-- индекс для быстрого поиска дочерних элементов внутри каталога
CREATE INDEX IF NOT EXISTS idx_nodes_parent ON nodes(parent_id);

-- создаем корневой каталог (id = 1) при первой инициализации базы
INSERT OR IGNORE INTO nodes (id, parent_id, name, kind, mode, size, data, atime, mtime, ctime)
VALUES (1, NULL, '/', 'dir', 16877, 0, NULL, strftime('%s', 'now'), strftime('%s', 'now'), strftime('%s', 'now'));