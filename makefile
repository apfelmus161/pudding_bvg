CC = gcc
CFLAGS = $(shell pkg-config --cflags gtk+-3.0) -Wall -O2
LIBS = $(shell pkg-config --libs gtk+-3.0) -lcurl -ljson-c

BUILDPATH= ./build
TARGET = $(BUILDPATH)/bvg_monitor.exe 
SOURCES = monitor.c

all: $(TARGET)

$(TARGET): $(SOURCES)
	$(CC) $(CFLAGS) -o $(TARGET) $(SOURCES) $(LIBS)

clean:
	rm -f $(TARGET)

run: $(TARGET)
	./$(TARGET) config/config_example.json

maker:
	gcc -o $()/.bvg_config_maker bvg_config_maker.c -lcurl -ljson-c -Wall

.PHONY: all clean run
