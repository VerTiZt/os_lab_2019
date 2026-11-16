#include <arpa/inet.h>
#include <getopt.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

int main(int argc, char **argv) {
    char *ip = NULL;
    int port = -1;
    int bufsize = -1;

    static struct option options[] = {{"ip", required_argument, 0, 0},
                                      {"port", required_argument, 0, 0},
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
        fprintf(stderr, "Usage: %s --ip 127.0.0.1 --port 20001 --bufsize 1024\n",
            argv[0]);
        return 1;
    }

    char *sendline = malloc(bufsize);
    char *recvline = malloc(bufsize + 1);
    if (!sendline || !recvline) {
        perror("malloc");
        free(sendline);
        free(recvline);
        return 1;
    }

    int sockfd;
    struct sockaddr_in servaddr;

    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.sin_family = AF_INET;
    servaddr.sin_port = htons((uint16_t)port);

    if (inet_pton(AF_INET, ip, &servaddr.sin_addr) <= 0) {
        perror("inet_pton problem");
        free(sendline);
        free(recvline);
        return 1;
    }

    if ((sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        perror("socket problem");
        free(sendline);
        free(recvline);
        return 1;
    }

    write(1, "Enter string\n", 13);
    ssize_t n;
    while ((n = read(0, sendline, bufsize)) > 0) {
        if (sendto(sockfd, sendline, n, 0, (struct sockaddr *)&servaddr, sizeof(servaddr)) == -1) {
            perror("sendto problem");
            close(sockfd);
            free(sendline);
            free(recvline);
            return 1;
        }

        ssize_t n_recv = recvfrom(sockfd, recvline, bufsize, 0, NULL, NULL);
        if (n_recv == -1) {
            perror("recvfrom problem");
            close(sockfd);
            free(sendline);
            free(recvline);
            return 1;
        }

        recvline[n_recv] = '\0';
        printf("REPLY FROM SERVER= %s\n", recvline);
    }

    close(sockfd);
    free(sendline);
    free(recvline);
    return 0;
}