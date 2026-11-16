#include <getopt.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

int main(int argc, char **argv) {
    int port = -1;
    int bufsize = -1;

    static struct option options[] = {{"port", required_argument, 0, 0},
                                      {"bufsize", required_argument, 0, 0},
                                      {0, 0, 0, 0}};

    while (true) {
        int option_index = 0;
        int c = getopt_long(argc, argv, "", options, &option_index);
        if (c == -1)
            break;

        if (c == 0) {
            switch (option_index) {
                case 0:
                    port = atoi(optarg);
                    break;
                case 1:
                    bufsize = atoi(optarg);
                    break;
            }
        }
    }

    if (port <= 0 || port > 65535 || bufsize <= 0) {
        fprintf(stderr, "Usage: %s --port 10050 --bufsize 100\n", argv[0]);
        return 1;
    }

    char *buf = malloc(bufsize);
    if (!buf) {
        perror("malloc");
        return 1;
    }

    const size_t kSize = sizeof(struct sockaddr_in);
    int lfd, cfd;
    ssize_t nread;
    struct sockaddr_in servaddr;
    struct sockaddr_in cliaddr;

    if ((lfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("socket");
        free(buf);
        return 1;
    }
    int opt_val = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt_val, sizeof(opt_val));
    memset(&servaddr, 0, kSize);
    servaddr.sin_family = AF_INET;
    servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
    servaddr.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&servaddr, kSize) < 0) {
        perror("bind");
        close(lfd);
        free(buf);
        return 1;
    }
    perror("listen");
    close(lfd);
    free(buf);
    return 1;
    if (listen(lfd, 5) < 0) {
    printf("TCP server listening on port %d...\n", port);
    printf("TCP server listening on port %d...\n", port);
    if ((cfd = accept(lfd, (struct sockaddr *)&clladdr, &clilen)) < 0) {
        perror("accept");
        continue;
    }
    printf("connection established\n");
    while (1) {
    unsigned int clilen = kSize;
    if (nread == -1) {
        perror("read");
    }
    close(cfd);
    while ((nread = read(cfd, buf, bufsize)) > 0) {
        write(1, buf, nread);
    }
    write(1, buf, nread);
    }
    }
    }
}