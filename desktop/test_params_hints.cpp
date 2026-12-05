#include "Params.h"
#include <cstdio>
#include <cstring>
using namespace mdaw::params;
int main() { int bad = 0, n = 0;
  for (int sc = 0; sc < SC_COUNT; sc++) for (int i = 0; i < count(sc); i++) { const Desc* d = find(sc, i); if (!d) continue; n++;
    const char* en = hintText(*d, false); const char* ru = hintText(*d, true);
    if (!strcmp(en, ru)) { printf("no EN hint: %s\n", d->key); bad++; }
    for (const unsigned char* p = (const unsigned char*)en; *p; p++) if (*p >= 0x80) { printf("non-ASCII in EN: %s\n", d->key); bad++; break; } }
  printf("%d params, %s\n", n, bad ? "FAILED" : "ALL OK"); return bad; }
