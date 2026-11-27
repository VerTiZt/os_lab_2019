#include <arpa/inet.h>
#include <getopt.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

int main(int argc, char *argv[]) {
  char *ip = NULL;
  int port = -1;
  int bufsize = -1;

  static struct option options[] = {{"ip", required_argument, 0, 0},
                                    {"port", required_argument, 0, 0},
                                    {"bufsize", required_argument, 0, 0},
                                    {0, 0, 0, 0}};

  // разбираем аргументы командной строки
  while (true) {
    int option_index = 0;
    int c = getopt_long(argc, argv, "", options, &option_index);
    if (c == -1)
      break;

    if (c == 0) {
      switch (option_index) {
      case 0:
        ip = optarg;
        break;
      case 1:
        port = atoi(optarg);
        break;
      case 2:
        bufsize = atoi(optarg);
        break;
      }
    }
  }

  if (!ip || port <= 0 || port > 65535 || bufsize <= 0) {
    fprintf(stderr, "Usage: %s --ip 127.0.0.1 --port 10050 --bufsize 100\n",
            argv[0]);
    return 1;
  }

  char *buf = malloc(bufsize);
  if (!buf) {
    perror("malloc");
    return 1;
  }

  int fd;
  ssize_t nread;
  struct sockaddr_in servaddr;

  // создаем потоковый tcp-сокет
  if ((fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    perror("socket creating");
    free(buf);
    return 1;
  }

  memset(&servaddr, 0, sizeof(servaddr));
  servaddr.sin_family = AF_INET;

  // переводим строковый ip в бинарный формат
  if (inet_pton(AF_INET, ip, &servaddr.sin_addr) <= 0) {
    perror("bad address");
    close(fd);
    free(buf);
    return 1;
  }

  servaddr.sin_port = htons((uint16_t)port);

  // устанавливаем соединение с сервером
  if (connect(fd, (struct sockaddr *)&servaddr, sizeof(servaddr)) < 0) {
    perror("connect");
    close(fd);
    free(buf);
    return 1;
  }

  // читаем ввод с клавиатуры (0) и отправляем в сокет (fd)
  write(1, "Input message to send\n", 22);
  while ((nread = read(0, buf, bufsize)) > 0) {
    if (write(fd, buf, nread) < 0) {
      perror("write");
      close(fd);
      free(buf);
      return 1;
    }
  }

  close(fd);
  free(buf);
  return 0;
}