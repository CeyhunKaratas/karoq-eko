#include "dtc_parse.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

int dtcDecode(const char* service, const char* raw, char out[][6], int maxCodes) {
  // join the data of all lines: drop "N:" prefixes and the 3-digit length line
  char hex[512];
  int n = 0;
  const char* p = raw;
  while (*p && n < (int)sizeof(hex) - 1) {
    const char* end = strchr(p, '|');
    int len = end ? (int)(end - p) : (int)strlen(p);
    const char* colon = (const char*)memchr(p, ':', len);
    const char* d = colon ? colon + 1 : p;
    int dl = len - (int)(d - p);
    bool lengthLine = !colon && len == 3 && end;  // "00A" before multi-frame data
    if (!lengthLine) {
      for (int i = 0; i < dl && n < (int)sizeof(hex) - 1; i++) {
        if (hexv(d[i]) < 0) return -1;  // text: NO DATA, ERROR, TIMEOUT...
        hex[n++] = d[i];
      }
    }
    p = end ? end + 1 : p + len;
  }
  hex[n] = 0;

  // positive answer: service + 0x40 ("03" -> "43", "0A" -> "4A")
  char want[3] = {'4', service[1], 0};
  if (n < 4 || hex[0] != want[0] || toupper(hex[1]) != toupper(want[1])) return -1;
  int count = hexv(hex[2]) * 16 + hexv(hex[3]);
  int found = 0;
  for (int i = 0; i < count && found < maxCodes; i++) {
    int o = 4 + i * 4;
    if (o + 4 > n) break;
    int b1 = hexv(hex[o]) * 16 + hexv(hex[o + 1]);
    int b2 = hexv(hex[o + 2]) * 16 + hexv(hex[o + 3]);
    if (b1 == 0 && b2 == 0) continue;  // padding
    static const char letter[] = "PCBU";
    const char* hx = "0123456789ABCDEF";
    out[found][0] = letter[b1 >> 6];
    out[found][1] = '0' + ((b1 >> 4) & 3);
    out[found][2] = hx[b1 & 15];
    out[found][3] = hx[b2 >> 4];
    out[found][4] = hx[b2 & 15];
    out[found][5] = 0;
    found++;
  }
  return found;
}
