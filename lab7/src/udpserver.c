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
        fprintf(stderr, "Usage: %s --port 20001 --bufsize 1024\n", argv[0]);
        return 1;
    }

    char *mesg = malloc(bufsize + 1);
    if (!mesg) {
        perror("malloc");
        return 1;
    }

    int sockfd;
    char ipadr[16];
    struct sockaddr_in servaddr;
    struct sockaddr_in cliaddr;

    if ((sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        perror("socket problem");
        free(mesg);
        return 1;
    }

    int opt_val = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt_val, sizeof(opt_val));

    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.sin_family = AF_INET;
    servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
    servaddr.sin_port = htons((uint16_t)port);

    if (bind(sockfd, (struct sockaddr *)&servaddr, sizeof(servaddr)) < 0) {
        perror("bind problem");
        close(sockfd);
        free(mesg);
        return 1;
    }
    printf("SERVER starts on port %d...\n", port);

    while (1) {
        unsigned int len = sizeof(ciaddr);
        ssize_t n = recvfrom(sockfd, mesg, bufsize, 0, (struct sockaddr *)&ciaddr, &len);
        if (n < 0) {
            perror("recvfrom");
            close(sockfd);
            free(mesg);
            return 1;
        }
        mesg[n] = '\0';

        printf("REQUEST %s FROM %s : %d\n", mesg,
            inet_ntop(AF_INET, (void *)&ciaddr.sin_addr.s_addr, ipaddr, 16),
            ntohs(ciaddr.sin_port));

        if (sendto(sockfd, mesg, n, 0, (struct sockaddr *)&ciaddr, len) < 0) {
            perror("sendto");
            close(sockfd);
            free(mesg);
            return 1;
        }
    }
}