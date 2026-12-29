CFLAGS ?= -O2 -Wall -Wextra -Werror

.PHONY: all test clean
all: kb9012-lpc

kb9012-lpc: lpc/linux.c lpc/engine.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wl,-z,now $(LDFLAGS) -o $@ $< -lcrypto

lpc/test: lpc/test.c lpc/engine.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -UNDEBUG $(LDFLAGS) -o $@ $<

kb9012-diag: lpc/linux.c lpc/engine.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DDIAGNOSTIC_DUMP -std=c11 -Wl,-z,now $(LDFLAGS) -o $@ $< -lcrypto

lpc/test-diag: lpc/test.c lpc/engine.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DDIAGNOSTIC_DUMP -std=c11 -UNDEBUG $(LDFLAGS) -o $@ $<

lpc/a3/test: lpc/a3/test.c lpc/a3/engine.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -UNDEBUG $(LDFLAGS) -o $@ $<

test: kb9012-lpc kb9012-diag lpc/test lpc/test-diag lpc/a3/test
	./lpc/test
	./lpc/test-diag
	./lpc/a3/test
	python3 -m unittest -v

clean:
	$(RM) kb9012-lpc kb9012-diag lpc/test lpc/test-diag lpc/a3/test
