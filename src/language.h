#ifndef YALTE_LANGUAGE_H
#define YALTE_LANGUAGE_H

#include <stdbool.h>

typedef enum {
    YALTE_LANG_PLAIN = 0,
    YALTE_LANG_C,
    YALTE_LANG_CPP,
    YALTE_LANG_CSHARP,
    YALTE_LANG_JAVA,
    YALTE_LANG_JAVASCRIPT,
    YALTE_LANG_TYPESCRIPT,
    YALTE_LANG_GO,
    YALTE_LANG_RUST,
    YALTE_LANG_ZIG,
    YALTE_LANG_DART,
    YALTE_LANG_SWIFT,
    YALTE_LANG_KOTLIN,
    YALTE_LANG_SCALA,
    YALTE_LANG_PYTHON,
    YALTE_LANG_RUBY,
    YALTE_LANG_PERL,
    YALTE_LANG_LUA,
    YALTE_LANG_PHP,
    YALTE_LANG_SHELL,
    YALTE_LANG_POWERSHELL,
    YALTE_LANG_SQL,
    YALTE_LANG_JSON,
    YALTE_LANG_YAML,
    YALTE_LANG_TOML,
    YALTE_LANG_INI,
    YALTE_LANG_HTML,
    YALTE_LANG_XML,
    YALTE_LANG_CSS,
    YALTE_LANG_MARKDOWN,
    YALTE_LANG_SNIPPET,
    YALTE_LANG_COUNT,
} language_id_t;

language_id_t language_detect(const char *path, const char *first_line);
const char *language_name(language_id_t id);
const char *language_lsp_id(language_id_t id);
bool language_has_highlighter(language_id_t id);

#endif
