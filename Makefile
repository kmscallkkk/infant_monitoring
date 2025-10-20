# Makefile for Baby Monitoring System

CC = gcc
CFLAGS = -Wall -Wextra -O2 -pthread -I./src
LDFLAGS = -lpigpio -lwiringPi -lm -lrt

# Directories
SRC_DIR = src
BIN_DIR = bin

# Source files
COMMON_SRC = $(SRC_DIR)/common.c
NETWORK_SRC = $(SRC_DIR)/network.c
SENSORS_SRC = $(SRC_DIR)/sensors.c
HEALTH_SRC = $(SRC_DIR)/health_monitor.c
SAFETY_SRC = $(SRC_DIR)/safety_monitor.c
ACTIVITY_SRC = $(SRC_DIR)/activity_support.c

CLIENT_SRC = $(SRC_DIR)/main_client.c
SERVER_SRC = $(SRC_DIR)/main_server.c

# Common dependencies
COMMON_DEPS = $(COMMON_SRC) $(NETWORK_SRC)
ALL_DEPS = $(COMMON_DEPS) $(SENSORS_SRC) $(HEALTH_SRC) $(SAFETY_SRC) $(ACTIVITY_SRC)

# Targets
CLIENT = $(BIN_DIR)/baby_monitor_client
SERVER = $(BIN_DIR)/baby_monitor_server

.PHONY: all clean client server install

all: client server

client: $(CLIENT)

server: $(SERVER)

$(CLIENT): $(CLIENT_SRC) $(ALL_DEPS)
	@mkdir -p $(BIN_DIR)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

$(SERVER): $(SERVER_SRC) $(COMMON_DEPS)
	@mkdir -p $(BIN_DIR)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -rf $(BIN_DIR)

install: all
	sudo cp $(CLIENT) /usr/local/bin/
	sudo cp $(SERVER) /usr/local/bin/
	sudo cp cry_detector.py /usr/local/bin/
	sudo chmod +x /usr/local/bin/cry_detector.py