#include <getopt.h>
#include <limits.h>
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

struct FactorialArgs {
  uint64_t begin;
  uint64_t end;
  uint64_t mod;
  uint64_t result;
};
 // крестьянское умножение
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
// вычисляем факториал в [begin, end] по mod и с помощью крестьянского умножения (для больших чисел)
uint64_t Factorial(const struct FactorialArgs *args) {
  uint64_t ans = 1;
  for (uint64_t i = args->begin; i <= args->end; i++) {
    ans = MultModulo(ans, i, args->mod);
  }
  return ans;
}
// поток для вычисления факториала
void *ThreadFactorial(void *args) {
  struct FactorialArgs *fargs = (struct FactorialArgs *)args;
  fargs->result = Factorial(fargs);
  return NULL;
}

int main(int argc, char **argv) {
  int tnum = -1;
  int port = -1;

  while (true) {
    static struct option options[] = {{"port", required_argument, 0, 0},
                                      {"tnum", required_argument, 0, 0},
                                      {0, 0, 0, 0}};

    int option_index = 0;
    int c = getopt_long(argc, argv, "", options, &option_index);

    if (c == -1)
      break;

    switch (c) {
    case 0: {
      switch (option_index) {
      case 0:
        port = atoi(optarg);
        break;
      case 1:
        tnum = atoi(optarg);
        break;
      default:
        printf("Index %d is out of options\n", option_index);
      }
    } break;
    case '?':
      printf("Unknown argument\n");
      break;
    default:
      fprintf(stderr, "getopt returned character code 0%o?\n", c);
    }
  }

  if (port <= 0 || tnum <= 0) {
    fprintf(stderr, "Using: %s --port 20001 --tnum 4\n", argv[0]);
    return 1;
  }

  int server_fd = socket(AF_INET, SOCK_STREAM, 0); // ну сокет
  if (server_fd < 0) {
    perror("socket");
    return 1;
  }
// структура sockaddr_in для хранения адреса сервера
  struct sockaddr_in server;
  server.sin_family = AF_INET; // ipv4
  server.sin_port = htons((uint16_t)port); // перевод номера порта в сетевой порядок байтов
  server.sin_addr.s_addr = htonl(INADDR_ANY); // привязка к любому доступному сетевому интерфейсу

  int opt_val = 1;
  // разрешает повторное использование локального адреса (IP-адрес и порт) для сокета, даже если он находится в состоянии TIME_WAIT
  setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt_val, sizeof(opt_val));

  // связывает сокет с указанным адресом и портом
  if (bind(server_fd, (struct sockaddr *)&server, sizeof(server)) < 0) {
    perror("bind");
    close(server_fd);
    return 1;
  }
  // переводит сокет в режим прослушивания входящих соединений
  if (listen(server_fd, 128) < 0) {
    perror("listen");
    close(server_fd);
    return 1;
  }

  printf("Server listening at %d\n", port);

  // для принятия входящих соединений от клиентов
  while (true) {
    struct sockaddr_in client;
    socklen_t client_len = sizeof(client);
    // прога засыпает на этой строчке, пока не придет запрос на соединение от клиента
    int client_fd = accept(server_fd, (struct sockaddr *)&client, &client_len);

    if (client_fd < 0) {
      perror("accept");
      continue;
    }

    while (true) {
      unsigned int buffer_size = sizeof(uint64_t) * 3;
      char from_client[buffer_size];
      // читает данные из сокета клиента и сохраняет их в буфер from_client
      ssize_t read_bytes = recv(client_fd, from_client, buffer_size, 0);
      // ничего не пришло
      if (read_bytes == 0)
        break;
      // ошибка при чтении
      if (read_bytes < 0) {
        perror("recv");
        break;
      }
      // данные битые
      if ((size_t)read_bytes < buffer_size) {
        fprintf(stderr, "Client sent wrong data format\n");
        break;
      }

      uint64_t begin = 0;
      uint64_t end = 0;
      uint64_t mod = 0;
      // мемы вырезают 3 по 8 байт из буфера from_client и сохраняют их в переменные begin, end и mod
      memcpy(&begin, from_client, sizeof(uint64_t));
      memcpy(&end, from_client + sizeof(uint64_t), sizeof(uint64_t));
      memcpy(&mod, from_client + 2 * sizeof(uint64_t), sizeof(uint64_t));

      printf("Receive: %llu %llu %llu\n", (unsigned long long)begin,
             (unsigned long long)end, (unsigned long long)mod);

      pthread_t threads[tnum];
      struct FactorialArgs args[tnum];
      // раздаем потокам
      uint64_t total_nums = (end >= begin) ? (end - begin + 1) : 0;
      uint64_t chunk = total_nums / (uint64_t)tnum;
      uint64_t rem = total_nums % (uint64_t)tnum;
      uint64_t current = begin;
      // заполняем структуру и запускаем потоки
      for (int i = 0; i < tnum; i++) {
        uint64_t size = chunk + ((uint64_t)i < rem ? 1 : 0);
        if (size == 0) {
          args[i].begin = 1;
          args[i].end = 0;
        } else {
          args[i].begin = current;
          args[i].end = current + size - 1;
        }
        args[i].mod = mod;
        args[i].result = 1;
        current += size;

        if (pthread_create(&threads[i], NULL, ThreadFactorial, // создаем поток для вычисления факториала
                           (void *)&args[i]) != 0) {
          perror("pthread_create");
          close(client_fd);
          close(server_fd);
          return 1;
        }
      }
      // ждем завершения потоков и собираем результаты
      uint64_t total = 1 % mod;
      for (int i = 0; i < tnum; i++) {
        pthread_join(threads[i], NULL); // эвейт
        total = MultModulo(total, args[i].result, mod); // итоговая сумма
      }

      printf("Total: %llu\n", (unsigned long long)total);

      char buffer[sizeof(total)];
      memcpy(buffer, &total, sizeof(total)); // упаковывает ответ в буфер (8 байт)
      if (send(client_fd, buffer, sizeof(total), 0) < 0) { // отправка ответа клиенту
        perror("send");
        break;
      }
    }

    shutdown(client_fd, SHUT_RDWR);
    close(client_fd);
  }

  return 0;
}