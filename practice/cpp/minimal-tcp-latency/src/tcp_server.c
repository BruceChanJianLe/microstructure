#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 9090
#define BUFFER_SIZE 1024

int main(void) {
  int server_fd, client_fd;
  int opt = 1;
  char buffer[BUFFER_SIZE];

  struct sockaddr_in server_addr;
  struct sockaddr_in client_addr;
  socklen_t client_len = sizeof(client_addr);

  server_fd = socket(AF_INET, SOCK_STREAM, 0);

  if (server_fd < 0) {
    perror("socket");
    return EXIT_FAILURE;
  }

  if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
        &opt, sizeof(opt)) < 0) {
    perror("setsockopt(SO_REUSEADDR)");
    close(server_fd);
    return EXIT_FAILURE;
  }

  memset(&server_addr, 0, sizeof(server_addr));

  server_addr.sin_family = AF_INET;
  server_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  server_addr.sin_port = htons(PORT);

  if (bind(server_fd,
        (struct sockaddr *)&server_addr,
        sizeof(server_addr)) < 0) {
    perror("bind");
    close(server_fd);
    return EXIT_FAILURE;
  }

  if (listen(server_fd, 16) < 0) {
    perror("listen");
    close(server_fd);
    return EXIT_FAILURE;
  }

  printf("TCP latency server listening on 127.0.0.1:%d\n", PORT);

  client_fd = accept(server_fd,
      (struct sockaddr *)&client_addr,
      &client_len);

  if (client_fd < 0) {
    perror("accept");
    close(server_fd);
    return EXIT_FAILURE;
  }

  int nodelay = 1;

  if (setsockopt(client_fd,
        IPPROTO_TCP,
        TCP_NODELAY,
        &nodelay,
        sizeof(nodelay)) < 0) {
    perror("setsockopt(TCP_NODELAY)");
    close(client_fd);
    close(server_fd);
    return EXIT_FAILURE;
  }

  printf("TCP_NODELAY enabled\n");

  while (1) {
    ssize_t received = recv(client_fd,
        buffer,
        sizeof(buffer),
        0);

    if (received == 0) {
      printf("Client disconnected\n");
      break;
    }

    if (received < 0) {
      if (errno == EINTR) {
        continue;
      }

      perror("recv");
      break;
    }

    ssize_t sent = send(client_fd,
        buffer,
        received,
        MSG_NOSIGNAL);

    if (sent < 0) {
      perror("send");
      break;
    }
  }

  close(client_fd);
  close(server_fd);

  return EXIT_SUCCESS;
}
