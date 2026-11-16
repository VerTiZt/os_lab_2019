#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include "mult_modulo.h"

struct Server {
  char ip[255];
  int port;
};

struct ClientThreadArgs {
  struct Server server;
  uint64_t begin;
  uint64_t end;
  uint64_t mod;
  uint64_t result;
  bool success;
};

// uint64_t MultModulo(uint64_t a, uint64_t b, uint64_t mod) {
//   uint64_t result = 0;
//   a = a % mod;
//   while (b > 0) {
//     if (b % 2 == 1)
//       result = (result + a) % mod;
//     a = (a * 2) % mod;
//     b /= 2;
//   }
//   return result % mod;
// }
// из командной строки в 64-битное число
bool ConvertStringToUI64(const char *str, uint64_t *val) {
  char *end = NULL;
  errno = 0;
  unsigned long long i = strtoull(str, &end, 10);
  if (errno == ERANGE || errno != 0 || end == str || *end != '\0') {
    return false;
  }
  *val = i;
  return true;
}
// поток для обработки одного сервера
void *ProcessServer(void *arg) {
  struct ClientThreadArgs *targs = (struct ClientThreadArgs *)arg; // targs - указатель на структуру с аргументами для потока
  targs->success = false;
  targs->result = 1;

  // если диапазон пустой, обращаться к серверу не нужно
  if (targs->begin > targs->end) {
    targs->result = 1 % targs->mod;
    targs->success = true;
    return NULL;
  }

  struct sockaddr_in server; // структура для хранения адреса сервера
  memset(&server, 0, sizeof(server)); // обнуляем структуру, чтобы в неиспользуемых полях не было мусора
  server.sin_family = AF_INET; // IPv4
  server.sin_port = htons((uint16_t)targs->server.port); // перевод номера порта в сетевой порядок байтов
  // текстовый айпи в 32-битное число
  if (inet_pton(AF_INET, targs->server.ip, &server.sin_addr) <= 0) {
    fprintf(stderr, "Invalid IP address: %s\n", targs->server.ip);
    return NULL;
  }

  int sck = socket(AF_INET, SOCK_STREAM, 0); // создаем сокет
  if (sck < 0) {
    perror("socket");
    return NULL;
  }
  // подключаемся к серверу
  if (connect(sck, (struct sockaddr *)&server, sizeof(server)) < 0) {
    fprintf(stderr, "Connection failed to %s:%d\n", targs->server.ip,
            targs->server.port);
    close(sck);
    return NULL;
  }

  char task[sizeof(uint64_t) * 3]; // буфер для хранения данных, которые будут отправлены на сервер
  // снова вырезаем 3 по 8 байт из структуры targs и сохраняем их в буфер task
  memcpy(task, &targs->begin, sizeof(uint64_t));
  memcpy(task + sizeof(uint64_t), &targs->end, sizeof(uint64_t));
  memcpy(task + 2 * sizeof(uint64_t), &targs->mod, sizeof(uint64_t));

  if (send(sck, task, sizeof(task), 0) < 0) { // отправляем данные на сервер
    perror("send");
    close(sck);
    return NULL;
  }

  char response[sizeof(uint64_t)];
  ssize_t received = recv(sck, response, sizeof(response), 0); // получаем ответ от сервера (8 байт)
  if (received != sizeof(response)) {
    fprintf(stderr, "Receive failed from %s:%d\n", targs->server.ip,
            targs->server.port);
    close(sck);
    return NULL;
  }
  // вырезаем 8 байт из буфера response и сохраняем их в структуру targs
  memcpy(&targs->result, response, sizeof(uint64_t));
  targs->success = true;
  close(sck);
  return NULL;
}

int main(int argc, char **argv) {
  uint64_t k = 0;
  uint64_t mod = 0;
  bool k_set = false;
  bool mod_set = false;
  char servers[4096] = {'\0'}; // путь к файлу со списком серверов

  while (true) {
    static struct option options[] = {{"k", required_argument, 0, 0},
                                      {"mod", required_argument, 0, 0},
                                      {"servers", required_argument, 0, 0},
                                      {0, 0, 0, 0}};

    int option_index = 0;
    int c = getopt_long(argc, argv, "", options, &option_index);

    if (c == -1)
      break;

    switch (c) {
    case 0: {
      switch (option_index) {
      case 0:
        if (!ConvertStringToUI64(optarg, &k)) {
          fprintf(stderr, "Invalid k: %s\n", optarg);
          return 1;
        }
        k_set = true;
        break;
      case 1:
        if (!ConvertStringToUI64(optarg, &mod) || mod == 0) {
          fprintf(stderr, "Invalid mod: %s\n", optarg);
          return 1;
        }
        mod_set = true;
        break;
      case 2:
        if (strlen(optarg) >= sizeof(servers)) { // защищает от переполнения буфера
          fprintf(stderr, "Servers path is too long\n");
          return 1;
        }
        strcpy(servers, optarg);
        break;
      default:
        printf("Index %d is out of options\n", option_index);
      }
    } break;
    case '?':
      printf("Arguments error\n");
      break;
    default:
      fprintf(stderr, "getopt returned character code 0%o?\n", c);
    }
  }

  if (!k_set || !mod_set || !strlen(servers)) {
    fprintf(stderr, "Using: %s --k 1000 --mod 5 --servers /path/to/file\n",
            argv[0]);
    return 1;
  }

  FILE *fp = fopen(servers, "r"); // открываем файл со списком серверов
  if (!fp) {
    perror("fopen");
    return 1;
  }

  struct Server *to = NULL;
  unsigned int servers_num = 0;
  char line[256];
  // читаем файл построчно, каждая строка должна быть в формате IP:PORT
  while (fgets(line, sizeof(line), fp)) {
    line[strcspn(line, "\r\n")] = '\0'; // удаляем символы перевода строки
    if (strlen(line) == 0)
      continue;

    char *colon = strchr(line, ':'); // ищет двоеточие в строке, которое разделяет IP и PORT
    if (!colon) {
      fprintf(stderr, "Invalid server line: %s\n", line);
      fclose(fp);
      free(to);
      return 1;
    }

    *colon = '\0'; // заменяет двоеточие на нулевой символ, чтобы разделить IP и PORT
    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535) {
      fprintf(stderr, "Invalid port: %s\n", colon + 1);
      fclose(fp);
      free(to);
      return 1;
    }

    struct Server *tmp =
        realloc(to, sizeof(struct Server) * (servers_num + 1)); // расширяет массив структур to на один для каждой новой строки из файла
    if (!tmp) {
      perror("realloc");
      fclose(fp);
      free(to);
      return 1;
    }
    to = tmp;
    strncpy(to[servers_num].ip, line, sizeof(to[servers_num].ip) - 1);
    to[servers_num].ip[sizeof(to[servers_num].ip) - 1] = '\0';
    to[servers_num].port = port;
    servers_num++;
  }
  fclose(fp);

  if (servers_num == 0) {
    fprintf(stderr, "No servers found in %s\n", servers);
    return 1;
  }

  // создаем массив потоков и массив структур с аргументами для каждого потока
  pthread_t *threads = malloc(sizeof(pthread_t) * servers_num);
  struct ClientThreadArgs *targs =
      malloc(sizeof(struct ClientThreadArgs) * servers_num);

  uint64_t chunk = k / servers_num; // количество чисел, которые будет обрабатывать каждый сервер
  uint64_t rem = k % servers_num;
  uint64_t current = 1;

  // запуск потоков для каждого сервера и расчет факториалов
  for (unsigned int i = 0; i < servers_num; i++) {
    uint64_t size = chunk + (i < rem ? 1 : 0);
    targs[i].server = to[i];
    if (size == 0) {
      targs[i].begin = 1;
      targs[i].end = 0;
    } else {
      targs[i].begin = current;
      targs[i].end = current + size - 1;
    }
    targs[i].mod = mod;
    current += size;

    if (pthread_create(&threads[i], NULL, ProcessServer, &targs[i]) != 0) {
      perror("pthread_create");
      free(threads);
      free(targs);
      free(to);
      return 1;
    }
  }

  uint64_t total = 1 % mod;
  // ждем завершения потоков и собираем результаты в тотал
  for (unsigned int i = 0; i < servers_num; i++) {
    pthread_join(threads[i], NULL);
    if (!targs[i].success) {
      fprintf(stderr, "Server %s:%d failed\n", to[i].ip, to[i].port);
      free(threads);
      free(targs);
      free(to);
      return 1;
    }
    total = MultModulo(total, targs[i].result, mod);
  }

  printf("answer: %llu\n", (unsigned long long)total);

  free(threads);
  free(targs);
  free(to);
  return 0;
}