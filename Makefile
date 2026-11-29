CC      = gcc
WINDRES = windres
CFLAGS  = -std=c11 -O2 -Wall -Wextra -DUNICODE -D_UNICODE
LDFLAGS = -municode -mwindows -lwinmm -lcomctl32 -lcomdlg32 -lshell32 -lgdi32 -luser32

TARGET  = wavplayer.exe
SRCS    = main.c wav.c player.c
OBJS    = $(SRCS:.c=.o) app_res.o

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) -o $(TARGET) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

app_res.o: app.rc app.manifest app.ico resource.h
	$(WINDRES) app.rc -o app_res.o

clean:
	del /Q $(OBJS) $(TARGET) 2>nul || exit 0

.PHONY: all clean
