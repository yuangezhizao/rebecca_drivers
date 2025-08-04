CC = gcc
CFLAGS = -Wall -O2 -pthread
LDFLAGS = -lm -lpthread

TARGET = opt3001-daemon
OBJS = opt3001-daemon.o

PREFIX = /usr/local
BINDIR = $(PREFIX)/bin
SYSTEMD_DIR = /etc/systemd/system

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS)

install: $(TARGET)
	install -m 755 $(TARGET) $(BINDIR)
	install -m 644 opt3001-brightness.service $(SYSTEMD_DIR)
	systemctl daemon-reload
	systemctl enable opt3001-brightness.service
	systemctl start opt3001-brightness.service

uninstall:
	systemctl stop opt3001-brightness.service
	systemctl disable opt3001-brightness.service
	rm -f $(BINDIR)/$(TARGET)
	rm -f $(SYSTEMD_DIR)/opt3001-brightness.service
	systemctl daemon-reload