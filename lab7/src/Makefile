# компилятор и флаги
CC = gcc
CFLAGS = -Wall -Wextra

# список всех исполняемых файлов
TARGETS = udpserver udpclient tcpserver tcpclient

# сборка всех программ
all: $(TARGETS)

# линковка каждой программы из своего объектного файла
$(TARGETS): %: %.o
	$(CC) $(CFLAGS) $< -o $@

# компиляция исходников в объектные файлы
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

# очистка бинарных и объектных файлов
clean:
	rm -f *.o $(TARGETS)

.PHONY: all clean