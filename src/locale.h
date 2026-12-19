#ifndef YALTE_LOCALE_H
#define YALTE_LOCALE_H

#include <stddef.h>

void locale_set(const char *lang);
const char *locale_current(void);
const char *locale_tr(const char *key, const char *fallback);
void locale_format_int(long value, char *out, size_t cap);

#endif
