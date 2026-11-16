# компилятор и общие флаги сборки
CC = gcc
CFLAGS = -Wall -Wextra -pthread

# цель по умолчанию
all: server client

# создание статической библиотеки из объектного файла
libmultmodulo.a: mult_modulo.o
	ar rcs libmultmodulo.a mult_modulo.o

# линковка сервера с библиотекой
server: server.o libmultmodulo.a
	$(CC) $(CFLAGS) server.o -L. -lmultmodulo -o server

# линковка клиента с библиотекой
client: client.o libmultmodulo.a
	$(CC) $(CFLAGS) client.o -L. -lmultmodulo -o client

# зависимость объектных файлов от заголовочного файла
server.o client.o mult_modulo.o: mult_modulo.h

# шаблонное правило компиляции любого .c файла в .o
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

# удаление всех сгенерированных бинарных файлов, включая библиотеку
clean:
	rm -f *.o *.a server client

.PHONY: all clean