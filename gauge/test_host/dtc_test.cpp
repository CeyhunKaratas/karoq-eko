#include <cstdio>
#include <cstring>
#include "dtc_parse.h"
static int fails = 0;
static void check(const char* svc, const char* raw, int wantN, const char* first) {
  char c[16][6];
  int n = dtcDecode(svc, raw, c, 16);
  bool ok = n == wantN && (!first || (n > 0 && !strcmp(c[0], first)));
  printf("%s %-36s -> %d %s\n", ok ? "ok  " : "FAIL", raw, n, n > 0 ? c[0] : "");
  if (!ok) fails++;
}
int main() {
  check("03", "4300", 0, nullptr);
  check("03", "43010562", 1, "P0562");
  check("03", "43020562C101", 2, "P0562");      // P0562 + U0101
  check("07", "4700", 0, nullptr);
  check("0A", "4A0135010000", 1, "P3501");
  check("03", "NODATA", -1, nullptr);
  check("03", "TIMEOUT", -1, nullptr);
  check("03", "7F0311", -1, nullptr);
  check("03", "00A|0:4304056201|1:66C1010000000000", 3, "P0562");
  if (fails) printf("%d FAILED\n", fails); else printf("OK\n");
  return fails;
}
