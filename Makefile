CC     = gcc
CFLAGS = -O2 -Wall -std=c99 -D_GNU_SOURCE
LIBS   = -lrtlsdr -lfftw3f -lm -lpthread -lncurses

SRCS   = src/main.c src/rtl_source.c src/fft.c src/decoder.c src/display.c
TARGET = atlantis_sonde

all: $(TARGET)

$(TARGET): $(SRCS) src/config.h src/sonde.h src/rtl_source.h src/fft.h src/decoder.h src/display.h
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LIBS)

clean:
	rm -f $(TARGET)

# Abhängigkeiten installieren (Debian/Ubuntu):
deps:
	sudo apt update && sudo apt install -y \
	    librtlsdr-dev \
	    libfftw3-dev \
	    libncurses-dev \
	    build-essential

.PHONY: all clean deps
