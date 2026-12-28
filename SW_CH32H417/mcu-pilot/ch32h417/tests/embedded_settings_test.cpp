#include "util/Settings.h"

#include <cmath>
#include <cstdio>

int main() {
  CSettings settings;
  settings.Put("test", "positive", static_cast<_REAL>(12.345678f));
  settings.Put("test", "negative", static_cast<_REAL>(-0.125f));
  settings.Put("test", "integer", -12345);

  const _REAL positive = settings.Get("test", "positive", _REAL(0));
  const _REAL negative = settings.Get("test", "negative", _REAL(0));
  const int integer = settings.Get("test", "integer", 0);
  if (std::fabs(positive-12.345678f)>0.000001f ||
      std::fabs(negative+0.125f)>0.000001f || integer!=-12345)
    return 1;
  std::printf("embedded settings numeric round trip: PASS\n");
  return 0;
}
