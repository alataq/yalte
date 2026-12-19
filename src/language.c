#include "language.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    const char *name;
    const char *lsp_id;
    const char *const *extensions;
    size_t extension_count;
} language_info_t;

static const char *const EXT_C[] = {".c", ".h"};
static const char *const EXT_CPP[] = {".cc", ".cpp", ".cxx", ".hpp", ".hh",
                                      ".hxx", ".ipp", ".tpp", ".ino", ".mm"};
static const char *const EXT_CSHARP[] = {".cs", ".csx"};
static const char *const EXT_JAVA[] = {".java"};
static const char *const EXT_JS[] = {".js", ".mjs", ".cjs", ".jsx"};
static const char *const EXT_TS[] = {".ts", ".tsx", ".mts", ".cts"};
static const char *const EXT_GO[] = {".go"};
static const char *const EXT_RUST[] = {".rs"};
static const char *const EXT_ZIG[] = {".zig"};
static const char *const EXT_DART[] = {".dart"};
static const char *const EXT_SWIFT[] = {".swift"};
static const char *const EXT_KOTLIN[] = {".kt", ".kts"};
static const char *const EXT_SCALA[] = {".scala", ".sc"};
static const char *const EXT_PYTHON[] = {".py", ".pyw", ".pyi"};
static const char *const EXT_RUBY[] = {".rb", ".rake", ".gemspec"};
static const char *const EXT_PERL[] = {".pl", ".pm", ".t"};
static const char *const EXT_LUA[] = {".lua"};
static const char *const EXT_PHP[] = {".php", ".phtml", ".php3", ".php4",
                                      ".php5"};
static const char *const EXT_SHELL[] = {".sh", ".bash", ".zsh", ".ksh",
                                        ".fish", ".ash", ".dash"};
static const char *const EXT_POWERSHELL[] = {".ps1", ".psm1", ".psd1"};
static const char *const EXT_SQL[] = {".sql", ".psql", ".mysql", ".sqlite"};
static const char *const EXT_JSON[] = {".json", ".jsonc", ".json5"};
static const char *const EXT_YAML[] = {".yaml", ".yml"};
static const char *const EXT_TOML[] = {".toml"};
static const char *const EXT_INI[] = {".ini", ".cfg", ".conf", ".properties",
                                      ".editorconfig"};
static const char *const EXT_HTML[] = {".html", ".htm", ".xhtml"};
static const char *const EXT_XML[] = {".xml", ".xsl", ".xslt", ".svg",
                                      ".plist", ".xsd", ".wsdl"};
static const char *const EXT_CSS[] = {".css", ".scss", ".sass", ".less"};
static const char *const EXT_MARKDOWN[] = {".md", ".markdown", ".mdx"};
static const char *const EXT_SNIPPET[] = {".snippet"};

static const language_info_t LANGUAGES[YALTE_LANG_COUNT] = {
    [YALTE_LANG_PLAIN] = {"Plain Text", "plaintext", NULL, 0},
    [YALTE_LANG_C] = {"C", "c", EXT_C, sizeof(EXT_C) / sizeof(EXT_C[0])},
    [YALTE_LANG_CPP] = {"C++", "cpp", EXT_CPP,
                        sizeof(EXT_CPP) / sizeof(EXT_CPP[0])},
    [YALTE_LANG_CSHARP] = {"C#", "csharp", EXT_CSHARP,
                           sizeof(EXT_CSHARP) / sizeof(EXT_CSHARP[0])},
    [YALTE_LANG_JAVA] = {"Java", "java", EXT_JAVA,
                         sizeof(EXT_JAVA) / sizeof(EXT_JAVA[0])},
    [YALTE_LANG_JAVASCRIPT] = {"JavaScript", "javascript", EXT_JS,
                               sizeof(EXT_JS) / sizeof(EXT_JS[0])},
    [YALTE_LANG_TYPESCRIPT] = {"TypeScript", "typescript", EXT_TS,
                               sizeof(EXT_TS) / sizeof(EXT_TS[0])},
    [YALTE_LANG_GO] = {"Go", "go", EXT_GO,
                       sizeof(EXT_GO) / sizeof(EXT_GO[0])},
    [YALTE_LANG_RUST] = {"Rust", "rust", EXT_RUST,
                         sizeof(EXT_RUST) / sizeof(EXT_RUST[0])},
    [YALTE_LANG_ZIG] = {"Zig", "zig", EXT_ZIG,
                        sizeof(EXT_ZIG) / sizeof(EXT_ZIG[0])},
    [YALTE_LANG_DART] = {"Dart", "dart", EXT_DART,
                         sizeof(EXT_DART) / sizeof(EXT_DART[0])},
    [YALTE_LANG_SWIFT] = {"Swift", "swift", EXT_SWIFT,
                          sizeof(EXT_SWIFT) / sizeof(EXT_SWIFT[0])},
    [YALTE_LANG_KOTLIN] = {"Kotlin", "kotlin", EXT_KOTLIN,
                           sizeof(EXT_KOTLIN) / sizeof(EXT_KOTLIN[0])},
    [YALTE_LANG_SCALA] = {"Scala", "scala", EXT_SCALA,
                          sizeof(EXT_SCALA) / sizeof(EXT_SCALA[0])},
    [YALTE_LANG_PYTHON] = {"Python", "python", EXT_PYTHON,
                           sizeof(EXT_PYTHON) / sizeof(EXT_PYTHON[0])},
    [YALTE_LANG_RUBY] = {"Ruby", "ruby", EXT_RUBY,
                         sizeof(EXT_RUBY) / sizeof(EXT_RUBY[0])},
    [YALTE_LANG_PERL] = {"Perl", "perl", EXT_PERL,
                         sizeof(EXT_PERL) / sizeof(EXT_PERL[0])},
    [YALTE_LANG_LUA] = {"Lua", "lua", EXT_LUA,
                        sizeof(EXT_LUA) / sizeof(EXT_LUA[0])},
    [YALTE_LANG_PHP] = {"PHP", "php", EXT_PHP,
                        sizeof(EXT_PHP) / sizeof(EXT_PHP[0])},
    [YALTE_LANG_SHELL] = {"Shell", "shellscript", EXT_SHELL,
                          sizeof(EXT_SHELL) / sizeof(EXT_SHELL[0])},
    [YALTE_LANG_POWERSHELL] = {"PowerShell", "powershell", EXT_POWERSHELL,
                               sizeof(EXT_POWERSHELL) /
                                   sizeof(EXT_POWERSHELL[0])},
    [YALTE_LANG_SQL] = {"SQL", "sql", EXT_SQL,
                        sizeof(EXT_SQL) / sizeof(EXT_SQL[0])},
    [YALTE_LANG_JSON] = {"JSON", "json", EXT_JSON,
                         sizeof(EXT_JSON) / sizeof(EXT_JSON[0])},
    [YALTE_LANG_YAML] = {"YAML", "yaml", EXT_YAML,
                         sizeof(EXT_YAML) / sizeof(EXT_YAML[0])},
    [YALTE_LANG_TOML] = {"TOML", "toml", EXT_TOML,
                         sizeof(EXT_TOML) / sizeof(EXT_TOML[0])},
    [YALTE_LANG_INI] = {"INI", "ini", EXT_INI,
                        sizeof(EXT_INI) / sizeof(EXT_INI[0])},
    [YALTE_LANG_HTML] = {"HTML", "html", EXT_HTML,
                         sizeof(EXT_HTML) / sizeof(EXT_HTML[0])},
    [YALTE_LANG_XML] = {"XML", "xml", EXT_XML,
                        sizeof(EXT_XML) / sizeof(EXT_XML[0])},
    [YALTE_LANG_CSS] = {"CSS", "css", EXT_CSS,
                        sizeof(EXT_CSS) / sizeof(EXT_CSS[0])},
    [YALTE_LANG_MARKDOWN] = {"Markdown", "markdown", EXT_MARKDOWN,
                             sizeof(EXT_MARKDOWN) / sizeof(EXT_MARKDOWN[0])},
    [YALTE_LANG_SNIPPET] = {"Snippet", "snippet", EXT_SNIPPET,
                            sizeof(EXT_SNIPPET) / sizeof(EXT_SNIPPET[0])},
};

static bool ci_ends_with(const char *text, const char *suffix) {
    size_t tl = strlen(text);
    size_t sl = strlen(suffix);
    if (sl > tl) {
        return false;
    }
    text += tl - sl;
    for (size_t i = 0; i < sl; i++) {
        if (tolower((unsigned char)text[i]) !=
            tolower((unsigned char)suffix[i])) {
            return false;
        }
    }
    return true;
}

static bool ci_equals(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool shebang_has(const char *line, const char *word) {
    if (line == NULL || strncmp(line, "#!", 2) != 0) {
        return false;
    }
    return strstr(line + 2, word) != NULL;
}

static language_id_t detect_shebang(const char *first_line) {
    if (first_line == NULL || strncmp(first_line, "#!", 2) != 0) {
        return YALTE_LANG_PLAIN;
    }
    if (shebang_has(first_line, "python")) {
        return YALTE_LANG_PYTHON;
    }
    if (shebang_has(first_line, "ruby")) {
        return YALTE_LANG_RUBY;
    }
    if (shebang_has(first_line, "perl")) {
        return YALTE_LANG_PERL;
    }
    if (shebang_has(first_line, "node") || shebang_has(first_line, "deno") ||
        shebang_has(first_line, "bun")) {
        return YALTE_LANG_JAVASCRIPT;
    }
    if (shebang_has(first_line, "php")) {
        return YALTE_LANG_PHP;
    }
    if (shebang_has(first_line, "lua")) {
        return YALTE_LANG_LUA;
    }
    if (shebang_has(first_line, "pwsh") ||
        shebang_has(first_line, "powershell")) {
        return YALTE_LANG_POWERSHELL;
    }
    if (shebang_has(first_line, "bash") || shebang_has(first_line, "zsh") ||
        shebang_has(first_line, "ksh") || shebang_has(first_line, "/sh") ||
        shebang_has(first_line, " sh") || shebang_has(first_line, "dash") ||
        shebang_has(first_line, "fish")) {
        return YALTE_LANG_SHELL;
    }
    return YALTE_LANG_PLAIN;
}

language_id_t language_detect(const char *path, const char *first_line) {
    if (path != NULL && *path != '\0') {
        const char *base = strrchr(path, '/');
        base = base != NULL ? base + 1 : path;
        if (ci_equals(base, "Makefile") || ci_equals(base, "GNUmakefile") ||
            ci_equals(base, "Dockerfile") || ci_equals(base, "Containerfile") ||
            ci_equals(base, ".bashrc") || ci_equals(base, ".zshrc") ||
            ci_equals(base, ".profile") || ci_equals(base, ".bash_profile") ||
            ci_equals(base, "Gemfile") || ci_equals(base, "Rakefile")) {
            if (ci_equals(base, "Gemfile") || ci_equals(base, "Rakefile")) {
                return YALTE_LANG_RUBY;
            }
            return YALTE_LANG_SHELL;
        }
        for (size_t i = 0; i < YALTE_LANG_COUNT; i++) {
            const language_info_t *info = &LANGUAGES[i];
            for (size_t e = 0; e < info->extension_count; e++) {
                if (ci_ends_with(base, info->extensions[e])) {
                    return (language_id_t)i;
                }
            }
        }
    }
    return detect_shebang(first_line);
}

const char *language_name(language_id_t id) {
    if (id < 0 || id >= YALTE_LANG_COUNT) {
        return "Plain Text";
    }
    return LANGUAGES[id].name;
}

const char *language_lsp_id(language_id_t id) {
    if (id < 0 || id >= YALTE_LANG_COUNT) {
        return "plaintext";
    }
    return LANGUAGES[id].lsp_id;
}

bool language_has_highlighter(language_id_t id) {
    return id > YALTE_LANG_PLAIN && id < YALTE_LANG_COUNT;
}
