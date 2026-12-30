/* fpga_flash2 - based on new_fpga_flash. Sends exactly the same commands to the
   programmer, but does not trust the status byte: it waits longer than the
   M25P40's worst case times and judges success only by reading the chip back.

   fpga_flash2 COM4 test              read only, changes nothing
   fpga_flash2 COM4 verify file.bin   read only, compares chip with file
   fpga_flash2 COM4 flash  file.bin   erase, blank check, write, verify

   On Linux use the device instead of COM4, for example /dev/ttyACM0.
   Build: gcc -O2 -o fpga_flash2 fpga_flash2.c  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE 256
#define CHIP (512 * 1024)
typedef unsigned char U8;

static void die(const char *m) { printf("\nERROR: %s\n", m); exit(1); }

/* ---- serial port: open_port, tx, rx_some (0 = timeout), Sleep ---- */
#ifdef _WIN32
#include <windows.h>
static HANDLE port;

static void open_port(const char *dev) {
  DCB dcb;
  COMMTIMEOUTS t;
  char name[32];
  if (strlen(dev) > 8) die("bad COM port name");
  sprintf(name, "\\\\.\\%s", dev);
  port = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
  if (port == INVALID_HANDLE_VALUE) die("cannot open the COM port");
  memset(&dcb, 0, sizeof dcb);
  dcb.DCBlength = sizeof dcb;
  if (!GetCommState(port, &dcb)) die("cannot read COM settings");
  dcb.BaudRate = CBR_115200; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
  if (!SetCommState(port, &dcb)) die("cannot set COM settings");
  t.ReadIntervalTimeout = 50; t.ReadTotalTimeoutConstant = 200; t.ReadTotalTimeoutMultiplier = 10;
  t.WriteTotalTimeoutConstant = 200; t.WriteTotalTimeoutMultiplier = 10;
  if (!SetCommTimeouts(port, &t)) die("cannot set COM timeouts");
  PurgeComm(port, PURGE_RXCLEAR | PURGE_TXCLEAR);   /* drop leftovers of an aborted run */
}

static void tx(const U8 *d, int n) {
  DWORD w = 0;
  if (!WriteFile(port, d, n, &w, NULL) || (int)w != n) die("could not send to the programmer");
}

static int rx_some(U8 *d, int n) {
  DWORD r = 0;
  if (!ReadFile(port, d, n, &r, NULL)) die("could not read from the programmer");
  return r;
}
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
static int port;

static void Sleep(int ms) { fflush(stdout); while (ms > 0) { int k = ms > 500 ? 500 : ms; usleep(k * 1000); ms -= k; } }

static void open_port(const char *dev) {
  struct termios t;
  port = open(dev, O_RDWR | O_NOCTTY);
  if (port < 0) {
    perror(dev);
    if (errno == EACCES) printf("Run it with sudo, or add yourself to the dialout group.\n");
    die("cannot open the serial port");
  }
  if (tcgetattr(port, &t)) die("that is not a serial port");
  /* raw mode: every byte value must pass through unchanged */
  t.c_iflag = 0; t.c_oflag = 0; t.c_lflag = 0;
  t.c_cflag = CS8 | CREAD | CLOCAL;
  t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
  cfsetispeed(&t, B115200); cfsetospeed(&t, B115200);
  if (tcsetattr(port, TCSANOW, &t)) die("cannot set up the serial port");
  tcflush(port, TCIOFLUSH);                         /* drop leftovers of an aborted run */
}

static void tx(const U8 *d, int n) {
  while (n > 0) {
    int w = write(port, d, n);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) die("could not send to the programmer");
    d += w; n -= w;
  }
  tcdrain(port);
}

static int rx_some(U8 *d, int n) {
  fd_set s;
  struct timeval tv = {0, 300000};
  int r;
  FD_ZERO(&s); FD_SET(port, &s);
  if (select(port + 1, &s, NULL, NULL, &tv) <= 0) return 0;
  r = read(port, d, n);
  if (r <= 0) die("could not read from the programmer");
  return r;
}
#endif

static int recv_(U8 *d, int n) {
  int got = 0, r;
  while (got < n && (r = rx_some(d + got, n - got)) > 0) got += r;
  return got;
}

static int status_(void) {               /* -1 = programmer did not answer */
  U8 c = 0x05, r;
  tx(&c, 1);
  return recv_(&r, 1) == 1 ? r : -1;
}

static void read_page(long a, U8 *b) {
  U8 c[5] = {0x0B, a >> 16, a >> 8, a, 0};
  tx(c, 5);
  if (recv_(b, PAGE) != PAGE) die("programmer stopped answering during a read");
}

static void write_page(long a, const U8 *b) {
  U8 c[5] = {0x06, 0x02, a >> 16, a >> 8, a};
  int i;
  tx(c, 5);
  Sleep(10);
  for (i = 0; i < 4; i++) { tx(b + i * 64, 64); Sleep(15); }
}

static int all(const U8 *b, U8 v) { int i; for (i = 0; i < PAGE; i++) if (b[i] != v) return 0; return 1; }

static int test(void) {
  int hist[257] = {0}, i, k, unstable = 0, ff = 0, zero = 0;
  U8 a[PAGE], b[PAGE];
  printf("Status byte, 50 reads:\n");
  for (i = 0; i < 50; i++) { hist[status_() + 1]++; Sleep(5); }
  for (i = 0; i < 257; i++) if (hist[i]) {
    if (i == 0) printf("  no answer x %d\n", hist[i]); else printf("  0x%02x x %d\n", i - 1, hist[i]);
  }
  if (hist[0]) die("the programmer board itself is not answering");
  printf("Reading 64 pages across the chip, 3 times each...\n");
  for (i = 0; i < 64; i++) {
    long ad = i * (CHIP / 64);
    read_page(ad, a);
    for (k = 0; k < 2; k++) { read_page(ad, b); if (memcmp(a, b, PAGE)) { unstable++; break; } }
    ff += all(a, 0xff); zero += all(a, 0x00);
    if (i == 0) { int j; printf("First 32 bytes:"); for (j = 0; j < 32; j++) printf("%s%02x", j % 16 ? " " : "\n  ", a[j]); printf("\n"); }
  }
  printf("  unstable: %d   all FF: %d   all 00: %d   (of 64)\n\nRESULT: ", unstable, ff, zero);
  if (unstable)        printf("UNSTABLE - same address reads differently. Wiring, power or FPGA still active.\n");
  else if (zero == 64) printf("ALL 00 - data line (MISO) stuck low, or chip not powered.\n");
  else if (ff == 64)   printf("ALL FF - chip is blank, or it is not answering at all.\n");
  else                 printf("STABLE - real data is being read. Use the verify command next.\n");
  return 0;
}

static int verify(const U8 *d, long pages) {
  long i, bad = 0, first = -1;
  U8 b[PAGE];
  for (i = 0; i < pages; i++) {
    read_page(i * PAGE, b);
    if (memcmp(b, d + i * PAGE, PAGE)) {
      if (first < 0) {
        int j, n = 0;
        first = i;
        printf("\nfirst bad page %ld:\n", i);
        for (j = 0; j < PAGE && n < 8; j++) if (b[j] != d[i * PAGE + j]) { printf("  byte %02x: read %02x, expected %02x\n", j, b[j], d[i * PAGE + j]); n++; }
      }
      bad++;
    }
    if (i % 16 == 0 || i == pages - 1) { printf("\rverifying %ld/%ld", i + 1, pages); fflush(stdout); }
  }
  if (bad) printf("\n\nRESULT: FAILED - %ld of %ld pages are wrong.\n", bad, pages);
  else     printf("\n\nRESULT: SUCCESS - all %ld pages match the file.\n", pages);
  return bad != 0;
}

static int flash(const U8 *d, long pages) {
  static const U8 erase[2] = {0x06, 0xC7};
  long i;
  int s;
  U8 b[PAGE];
  printf("status before: 0x%02x (ignored)\n", s = status_());
  if (s < 0) die("the programmer board is not answering");
  printf("erasing, please wait 15 seconds...\n");
  tx(erase, 2);
  Sleep(15000);
  for (i = 0; i < pages; i++) {
    read_page(i * PAGE, b);
    if (!all(b, 0xff)) {
      printf("page %ld is not blank (starts %02x %02x %02x %02x)\n", i, b[0], b[1], b[2], b[3]);
      die("the erase did not work. Nothing was written.");
    }
  }
  printf("chip is blank\n");
  for (i = 0; i < pages; i++) {
    write_page(i * PAGE, d + i * PAGE);
    if (i % 16 == 0 || i == pages - 1) { printf("\rwriting %ld/%ld", i + 1, pages); fflush(stdout); }
  }
  printf("\n");
  Sleep(50);
  return verify(d, pages);
}

int main(int argc, char **argv) {
  U8 *data = NULL;
  long pages = 0;

  if (argc < 3 || (strcmp(argv[2], "test") && argc < 4)) {
    printf("usage: %s PORT test\n       %s PORT verify file.bin\n       %s PORT flash file.bin\n", argv[0], argv[0], argv[0]);
    return 1;
  }
  if (argc >= 4) {
    long size;
    FILE *f = fopen(argv[3], "rb");
    if (!f) die("cannot open the file");
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > CHIP) die("file is empty or larger than the 512 KB chip");
    pages = (size + PAGE - 1) / PAGE;
    data = malloc(pages * PAGE);
    if (!data) die("out of memory");
    memset(data, 0xff, pages * PAGE);
    if (fread(data, 1, size, f) != (size_t)size) die("cannot read the file");
    fclose(f);
  }

  open_port(argv[1]);

  if (!strcmp(argv[2], "test"))   return test();
  if (!strcmp(argv[2], "verify")) return verify(data, pages);
  if (!strcmp(argv[2], "flash"))  return flash(data, pages);
  die("unknown command");
  return 1;
}
