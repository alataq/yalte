#include "syntax.h"

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

typedef enum {
    SCAN_CODE = 0,
    SCAN_MARKUP,
    SCAN_MARKDOWN,
    SCAN_SNIPPET,
} scan_mode_t;

enum {
    F_SLASH_COMMENT = 1u << 0,
    F_HASH_COMMENT = 1u << 1,
    F_DASH_COMMENT = 1u << 2,
    F_SEMICOLON_COMMENT = 1u << 3,
    F_C_BLOCK = 1u << 4,
    F_LUA_BLOCK = 1u << 5,
    F_SINGLE_QUOTE = 1u << 6,
    F_DOUBLE_QUOTE = 1u << 7,
    F_BACKTICK = 1u << 8,
    F_TRIPLE_QUOTES = 1u << 9,
    F_MULTILINE_STRINGS = 1u << 10,
    F_PREPROCESSOR = 1u << 11,
    F_VAR_DOLLAR = 1u << 12,
    F_VAR_AT = 1u << 13,
    F_KEY_COLON = 1u << 14,
    F_KEY_EQUALS = 1u << 15,
    F_SECTIONS = 1u << 16,
    F_HASH_COLOR = 1u << 17,
    F_AT_KEYWORD = 1u << 18,
    F_CASE_INSENSITIVE = 1u << 19,
    F_DECL_KEY = 1u << 20,
};

typedef struct {
    scan_mode_t mode;
    unsigned flags;
    const char *const *keywords;
    size_t keyword_count;
    const char *const *types;
    size_t type_count;
    const char *const *builtins;
    size_t builtin_count;
} lex_profile_t;

typedef struct {
    const lex_profile_t *profile;
    const char *block_close;
    int bracket_depth;
    char quote;
    bool triple_quote;
    bool fence;
    uint8_t lang;
} syntax_state_t;

/* ---------- keyword tables ---------- */

static const char *const C_KEYWORDS[] = {
    "auto", "break", "case", "const", "constexpr", "continue", "default",
    "do", "else", "enum", "extern", "for", "goto", "if", "inline", "register",
    "restrict", "return", "sizeof", "static", "struct", "switch", "typedef",
    "union", "volatile", "while", "true", "false", "NULL", "nullptr", "class",
    "public", "private", "protected", "virtual", "override", "final",
    "template", "typename", "namespace", "using", "new", "delete", "try",
    "catch", "throw", "this", "operator", "friend", "explicit", "mutable",
    "co_await", "co_return", "co_yield", "concept", "requires", "noexcept",
    "decltype", "alignas", "alignof", "static_assert", "thread_local",
};

static const char *const C_TYPES[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed",
    "unsigned", "bool", "_Bool", "wchar_t", "char8_t", "char16_t", "char32_t",
    "size_t", "ssize_t", "ptrdiff_t", "int8_t", "int16_t", "int32_t",
    "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t",
    "intptr_t", "FILE", "string", "string_view", "vector", "array", "map",
    "set", "unordered_map", "unordered_set", "shared_ptr", "unique_ptr",
    "optional", "variant", "pair", "tuple",
};

static const char *const JAVA_KEYWORDS[] = {
    "abstract", "assert", "break", "case", "catch", "class", "const",
    "continue", "default", "do", "else", "enum", "extends", "final",
    "finally", "for", "goto", "if", "implements", "import", "instanceof",
    "interface", "native", "new", "package", "private", "protected", "public",
    "return", "static", "strictfp", "super", "switch", "synchronized", "this",
    "throw", "throws", "transient", "try", "volatile", "while", "true",
    "false", "null", "var", "record", "sealed", "permits", "yield",
};

static const char *const JAVA_TYPES[] = {
    "boolean", "byte", "char", "double", "float", "int", "long", "short",
    "void", "String", "Object", "Integer", "Long", "Double", "Float",
    "Boolean", "Character", "Byte", "Short", "Number", "List", "Map", "Set",
    "ArrayList", "HashMap", "HashSet", "Optional", "Stream", "Collection",
    "Iterable", "Iterator", "Exception", "RuntimeException", "Thread",
};

static const char *const CSHARP_KEYWORDS[] = {
    "abstract", "as", "base", "break", "case", "catch", "checked", "class",
    "const", "continue", "default", "delegate", "do", "else", "enum", "event",
    "explicit", "extern", "false", "finally", "fixed", "for", "foreach",
    "goto", "if", "implicit", "in", "interface", "internal", "is", "lock",
    "namespace", "new", "null", "operator", "out", "override", "params",
    "private", "protected", "public", "readonly", "ref", "return", "sealed",
    "sizeof", "stackalloc", "static", "struct", "switch", "this", "throw",
    "true", "try", "typeof", "unchecked", "unsafe", "using", "var", "virtual",
    "volatile", "while", "async", "await", "record", "init", "required",
    "file", "global", "nameof", "when", "where", "yield", "partial", "get",
    "set", "value", "with",
};

static const char *const CSHARP_TYPES[] = {
    "bool", "byte", "char", "decimal", "double", "dynamic", "float", "int",
    "long", "object", "sbyte", "short", "string", "uint", "ulong", "ushort",
    "void", "nint", "nuint", "Task", "List", "Dictionary", "HashSet", "IEnumerable",
    "IList", "IDictionary", "Span", "Nullable", "Action", "Func",
};

static const char *const JS_KEYWORDS[] = {
    "async", "await", "break", "case", "catch", "class", "const", "continue",
    "debugger", "default", "delete", "do", "else", "export", "extends",
    "finally", "for", "from", "function", "get", "if", "import", "in",
    "instanceof", "let", "new", "of", "return", "set", "static", "super",
    "switch", "this", "throw", "try", "typeof", "var", "void", "while",
    "with", "yield", "true", "false", "null", "undefined", "as", "interface",
    "type", "enum", "implements", "private", "protected", "public",
    "readonly", "declare", "namespace", "abstract", "keyof", "infer",
    "satisfies", "is", "unknown", "never", "any", "string", "number",
    "boolean", "symbol", "bigint", "object", "module", "require", "target",
};

static const char *const JS_TYPES[] = {
    "Array", "Promise", "Record", "Partial", "Required", "Readonly", "Pick",
    "Omit", "Map", "Set", "WeakMap", "WeakSet", "Date", "RegExp", "Error",
    "JSON", "Math", "Object", "String", "Number", "Boolean", "Symbol",
    "BigInt", "Function", "HTMLElement", "Element", "Node", "Document",
    "Window", "console", "process", "Buffer",
};

static const char *const GO_KEYWORDS[] = {
    "break", "default", "func", "interface", "select", "case", "defer", "go",
    "map", "struct", "chan", "else", "goto", "package", "switch", "const",
    "fallthrough", "if", "range", "type", "continue", "for", "import",
    "return", "var", "true", "false", "nil", "iota",
};

static const char *const GO_TYPES[] = {
    "bool", "byte", "complex64", "complex128", "error", "float32", "float64",
    "int", "int8", "int16", "int32", "int64", "rune", "string", "uint",
    "uint8", "uint16", "uint32", "uint64", "uintptr", "any", "comparable",
};

static const char *const GO_BUILTINS[] = {
    "make", "len", "cap", "append", "new", "delete", "copy", "close", "panic",
    "recover", "print", "println", "complex", "real", "imag", "min", "max",
    "clear",
};

static const char *const RUST_KEYWORDS[] = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn",
    "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let",
    "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self",
    "Self", "static", "struct", "super", "trait", "true", "type", "unsafe",
    "use", "where", "while", "yield", "macro_rules", "Some", "None", "Ok",
    "Err",
};

static const char *const RUST_TYPES[] = {
    "bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize", "u8",
    "u16", "u32", "u64", "u128", "usize", "f32", "f64", "String", "Vec",
    "Option", "Result", "Box", "Rc", "Arc", "HashMap", "HashSet", "BTreeMap",
    "BTreeSet", "Cow", "Cell", "RefCell", "Path", "PathBuf", "OsString",
    "OsStr", "Iterator", "Clone", "Copy", "Debug", "Display", "Send", "Sync",
    "Sized", "Default", "PartialEq", "Eq", "PartialOrd", "Ord", "Hash",
};

static const char *const ZIG_KEYWORDS[] = {
    "addrspace", "align", "allowzero", "and", "anyframe", "anytype", "asm",
    "async", "await", "break", "callconv", "catch", "comptime", "const",
    "continue", "defer", "else", "enum", "errdefer", "error", "export",
    "extern", "fn", "for", "if", "inline", "linksection", "noalias",
    "noinline", "nosuspend", "opaque", "or", "orelse", "packed", "pub",
    "resume", "return", "struct", "suspend", "switch", "test", "threadlocal",
    "try", "union", "unreachable", "usingnamespace", "var", "volatile",
    "while", "true", "false", "null", "undefined",
};

static const char *const ZIG_TYPES[] = {
    "void", "noreturn", "type", "anyerror", "comptime_int", "comptime_float",
    "usize", "isize", "u8", "u16", "u32", "u64", "u80", "u128", "i8", "i16",
    "i32", "i64", "i80", "i128", "f16", "f32", "f64", "f80", "f128",
    "bool", "anyopaque",
};

static const char *const DART_KEYWORDS[] = {
    "abstract", "as", "assert", "async", "await", "break", "case", "catch",
    "class", "const", "continue", "covariant", "default", "deferred", "do",
    "dynamic", "else", "enum", "export", "extends", "extension", "external",
    "factory", "false", "final", "finally", "for", "Function", "get", "hide",
    "if", "implements", "import", "in", "interface", "is", "late", "library",
    "mixin", "new", "null", "on", "operator", "part", "required", "rethrow",
    "return", "set", "show", "static", "super", "switch", "sync", "this",
    "throw", "true", "try", "typedef", "var", "when", "while", "with", "yield",
};

static const char *const DART_TYPES[] = {
    "bool", "int", "double", "num", "String", "List", "Map", "Set", "Object",
    "void", "Future", "Stream", "Iterable", "Duration", "DateTime", "Uri",
    "RegExp", "Widget", "BuildContext",
};

static const char *const SWIFT_KEYWORDS[] = {
    "associatedtype", "class", "deinit", "enum", "extension", "fileprivate",
    "func", "import", "init", "inout", "internal", "let", "open", "operator",
    "private", "protocol", "public", "rethrows", "static", "struct",
    "subscript", "typealias", "var", "break", "case", "catch", "continue",
    "default", "defer", "do", "else", "fallthrough", "for", "guard", "if",
    "in", "repeat", "return", "throw", "switch", "where", "while", "as",
    "false", "is", "nil", "self", "Self", "super", "throws", "true", "try",
    "async", "await", "actor", "some", "any", "nonisolated", "isolated",
    "consuming", "borrowing", "package", "macro",
};

static const char *const SWIFT_TYPES[] = {
    "Bool", "Int", "Int8", "Int16", "Int32", "Int64", "UInt", "UInt8",
    "UInt16", "UInt32", "UInt64", "Float", "Double", "String", "Character",
    "Void", "Optional", "Array", "Dictionary", "Set", "Data", "URL", "Result",
};

static const char *const KOTLIN_KEYWORDS[] = {
    "as", "break", "class", "continue", "do", "else", "false", "for", "fun",
    "if", "in", "interface", "is", "null", "object", "package", "return",
    "super", "this", "throw", "true", "try", "typealias", "typeof", "val",
    "var", "when", "while", "by", "catch", "constructor", "delegate",
    "dynamic", "field", "file", "finally", "get", "import", "init", "param",
    "property", "receiver", "set", "setparam", "where", "actual", "abstract",
    "annotation", "companion", "const", "crossinline", "data", "enum",
    "expect", "external", "final", "infix", "inline", "inner", "internal",
    "lateinit", "noinline", "open", "operator", "out", "override", "private",
    "protected", "public", "reified", "sealed", "suspend", "tailrec", "vararg",
};

static const char *const KOTLIN_TYPES[] = {
    "Any", "Unit", "Nothing", "Boolean", "Byte", "Short", "Int", "Long",
    "Float", "Double", "Char", "String", "Array", "List", "MutableList", "Map",
    "MutableMap", "Set", "MutableSet", "Pair", "Triple", "IntArray", "LongArray",
};

static const char *const SCALA_KEYWORDS[] = {
    "abstract", "case", "catch", "class", "def", "do", "else", "extends",
    "false", "final", "finally", "for", "forSome", "if", "implicit", "import",
    "lazy", "match", "new", "null", "object", "override", "package",
    "private", "protected", "return", "sealed", "super", "this", "throw",
    "trait", "try", "true", "type", "val", "var", "while", "with", "yield",
    "given", "using", "enum", "export", "extension", "opaque", "open",
    "transparent", "inline", "derives", "end",
};

static const char *const SCALA_TYPES[] = {
    "Any", "AnyRef", "AnyVal", "Boolean", "Byte", "Char", "Double", "Float",
    "Int", "Long", "Short", "Unit", "Nothing", "Null", "String", "Option",
    "Some", "None", "List", "Seq", "Set", "Map", "Vector", "Either", "Future",
    "Try", "Left", "Right", "Success", "Failure",
};

static const char *const PY_KEYWORDS[] = {
    "and", "as", "assert", "async", "await", "break", "class", "continue",
    "def", "del", "elif", "else", "except", "finally", "for", "from",
    "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or",
    "pass", "raise", "return", "try", "while", "with", "yield", "match",
    "case", "self",
};

static const char *const PY_TYPES[] = {
    "str", "int", "float", "bool", "list", "dict", "set", "tuple", "bytes",
    "bytearray", "complex", "object", "range", "slice", "frozenset", "type",
    "None", "True", "False",
};

static const char *const RUBY_KEYWORDS[] = {
    "BEGIN", "END", "alias", "and", "begin", "break", "case", "class", "def",
    "defined?", "do", "else", "elsif", "end", "ensure", "false", "for", "if",
    "in", "module", "next", "nil", "not", "or", "redo", "rescue", "retry",
    "return", "self", "super", "then", "true", "undef", "unless", "until",
    "when", "while", "yield", "require", "require_relative", "include",
    "extend", "attr_reader", "attr_writer", "attr_accessor", "puts", "print",
};

static const char *const RUBY_TYPES[] = {
    "String", "Integer", "Float", "Array", "Hash", "Symbol", "TrueClass",
    "FalseClass", "NilClass", "Object", "Class", "Module", "Proc", "Regexp",
    "Range", "Struct", "Time", "File", "IO", "Numeric", "Enumerable",
};

static const char *const PERL_KEYWORDS[] = {
    "if", "elsif", "else", "unless", "while", "until", "for", "foreach", "do",
    "last", "next", "redo", "goto", "sub", "my", "our", "local", "state",
    "use", "no", "require", "package", "BEGIN", "END", "return", "die", "warn",
    "print", "printf", "say", "open", "close", "chomp", "chop", "push", "pop",
    "shift", "unshift", "splice", "split", "join", "map", "grep", "sort",
    "keys", "values", "each", "exists", "delete", "defined", "undef", "ref",
    "bless", "new", "eval", "exit", "eq", "ne", "lt", "gt", "le", "ge", "cmp",
};

static const char *const LUA_KEYWORDS[] = {
    "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
    "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return",
    "then", "true", "until", "while", "self", "require", "print", "pairs",
    "ipairs", "tostring", "tonumber", "type", "setmetatable", "getmetatable",
    "pcall", "xpcall", "assert", "error", "next", "select", "rawget",
    "rawset", "rawlen", "table", "string", "math", "io", "os", "coroutine",
};

static const char *const PHP_KEYWORDS[] = {
    "abstract", "and", "array", "as", "break", "callable", "case", "catch",
    "class", "clone", "const", "continue", "declare", "default", "die", "do",
    "echo", "else", "elseif", "empty", "enddeclare", "endfor", "endforeach",
    "endif", "endswitch", "endwhile", "enum", "eval", "exit", "extends",
    "final", "finally", "fn", "for", "foreach", "function", "global", "goto",
    "if", "implements", "include", "include_once", "instanceof", "insteadof",
    "interface", "isset", "list", "match", "namespace", "new", "or", "print",
    "private", "protected", "public", "readonly", "require", "require_once",
    "return", "static", "switch", "throw", "trait", "try", "unset", "use",
    "var", "while", "xor", "yield", "true", "false", "null", "self", "parent",
    "this",
};

static const char *const PHP_TYPES[] = {
    "int", "float", "string", "bool", "array", "object", "mixed", "void",
    "never", "iterable", "callable",
};

static const char *const SHELL_KEYWORDS[] = {
    "if", "then", "else", "elif", "fi", "for", "while", "until", "do",
    "done", "case", "esac", "function", "in", "select", "time", "export",
    "local", "readonly", "return", "exit", "break", "continue", "unset",
    "shift", "trap", "set", "source", "alias", "cd", "echo", "printf", "read",
    "test", "true", "false",
};

static const char *const POWERSHELL_KEYWORDS[] = {
    "begin", "break", "catch", "class", "continue", "data", "define", "do",
    "dynamicparam", "else", "elseif", "end", "exit", "filter", "finally",
    "for", "foreach", "from", "function", "if", "in", "inlinescript",
    "parallel", "param", "process", "return", "sequence", "switch", "throw",
    "trap", "try", "until", "using", "var", "while", "workflow", "enum",
    "hidden", "static", "public", "private", "default", "true", "false",
    "null",
};

static const char *const POWERSHELL_TYPES[] = {
    "bool", "byte", "char", "decimal", "double", "float", "int", "long",
    "sbyte", "short", "string", "uint", "ulong", "ushort", "void", "array",
    "hashtable", "psobject", "scriptblock", "switch", "xml",
};

static const char *const SQL_KEYWORDS[] = {
    "select", "from", "where", "insert", "into", "values", "update", "set",
    "delete", "create", "table", "drop", "alter", "add", "column", "index",
    "view", "join", "inner", "left", "right", "full", "outer", "on", "as",
    "and", "or", "not", "null", "is", "in", "like", "between", "exists",
    "case", "when", "then", "else", "end", "group", "by", "order", "asc",
    "desc", "having", "limit", "offset", "distinct", "union", "all", "primary",
    "key", "foreign", "references", "constraint", "default", "unique", "check",
    "begin", "commit", "rollback", "transaction", "grant", "revoke",
    "truncate", "if", "replace", "with", "recursive", "returning", "true",
    "false", "over", "partition", "window", "procedure", "function", "trigger",
    "database", "schema", "use", "explain", "analyze", "vacuum", "cross",
    "natural", "using", "declare", "cursor", "fetch", "open", "close",
    "deallocate", "prepare", "execute", "merge", "matched", "returning",
};

static const char *const SQL_TYPES[] = {
    "int", "integer", "smallint", "bigint", "decimal", "numeric", "float",
    "real", "double", "char", "varchar", "nvarchar", "text", "date", "time",
    "timestamp", "boolean", "bool", "blob", "json", "jsonb", "uuid", "serial",
    "bigserial", "money", "interval",
};

static const char *const SQL_BUILTINS[] = {
    "count", "sum", "avg", "min", "max", "coalesce", "nullif", "cast", "now",
    "current_date", "current_timestamp", "lower", "upper", "length",
    "substring", "trim", "concat", "round", "abs", "row_number", "rank",
    "dense_rank", "lead", "lag", "first_value", "last_value", "greatest",
    "least", "date_trunc", "extract",
};

static const char *const JSON_KEYWORDS[] = {"true", "false", "null"};

static const char *const YAML_KEYWORDS[] = {
    "true", "false", "null", "yes", "no", "on", "off", "~",
};

static const char *const TOML_KEYWORDS[] = {"true", "false", "inf", "nan"};

static const char *const INI_KEYWORDS[] = {
    "true", "false", "yes", "no", "on", "off", "null",
};

static const char *const CSS_KEYWORDS[] = {
    "auto", "none", "block", "inline", "inline-block", "flex", "grid",
    "contents", "table", "relative", "absolute", "fixed", "sticky", "static",
    "hidden", "visible", "scroll", "solid", "dashed", "dotted", "double",
    "bold", "italic", "normal", "center", "left", "right", "top", "bottom",
    "middle", "inherit", "initial", "unset", "revert", "transparent",
    "currentColor", "pointer", "default", "nowrap", "wrap", "row", "column",
    "border-box", "content-box", "important", "flex-start", "flex-end",
    "space-between", "space-around", "space-evenly", "stretch", "baseline",
    "cover", "contain", "repeat", "no-repeat", "uppercase", "lowercase",
    "capitalize", "underline", "break-word", "border", "padding", "margin",
};

#define CODE_COMMON (F_SLASH_COMMENT | F_C_BLOCK | F_SINGLE_QUOTE | F_DOUBLE_QUOTE)

static const lex_profile_t PROFILES[YALTE_LANG_COUNT] = {
    [YALTE_LANG_PLAIN] = {SCAN_CODE, 0, NULL, 0, NULL, 0, NULL, 0},
    [YALTE_LANG_C] = {SCAN_CODE, CODE_COMMON | F_PREPROCESSOR, C_KEYWORDS,
                      ARRAY_LEN(C_KEYWORDS), C_TYPES, ARRAY_LEN(C_TYPES), NULL,
                      0},
    [YALTE_LANG_CPP] = {SCAN_CODE, CODE_COMMON | F_PREPROCESSOR, C_KEYWORDS,
                        ARRAY_LEN(C_KEYWORDS), C_TYPES, ARRAY_LEN(C_TYPES), NULL,
                        0},
    [YALTE_LANG_CSHARP] = {SCAN_CODE, CODE_COMMON | F_BACKTICK
                           | F_MULTILINE_STRINGS, CSHARP_KEYWORDS,
                           ARRAY_LEN(CSHARP_KEYWORDS), CSHARP_TYPES,
                           ARRAY_LEN(CSHARP_TYPES), NULL, 0},
    [YALTE_LANG_JAVA] = {SCAN_CODE, CODE_COMMON, JAVA_KEYWORDS,
                         ARRAY_LEN(JAVA_KEYWORDS), JAVA_TYPES,
                         ARRAY_LEN(JAVA_TYPES), NULL, 0},
    [YALTE_LANG_JAVASCRIPT] = {SCAN_CODE, CODE_COMMON | F_BACKTICK
                               | F_MULTILINE_STRINGS, JS_KEYWORDS,
                               ARRAY_LEN(JS_KEYWORDS), JS_TYPES,
                               ARRAY_LEN(JS_TYPES), NULL, 0},
    [YALTE_LANG_TYPESCRIPT] = {SCAN_CODE, CODE_COMMON | F_BACKTICK
                               | F_MULTILINE_STRINGS, JS_KEYWORDS,
                               ARRAY_LEN(JS_KEYWORDS), JS_TYPES,
                               ARRAY_LEN(JS_TYPES), NULL, 0},
    [YALTE_LANG_GO] = {SCAN_CODE, CODE_COMMON | F_BACKTICK, GO_KEYWORDS,
                       ARRAY_LEN(GO_KEYWORDS), GO_TYPES, ARRAY_LEN(GO_TYPES),
                       GO_BUILTINS, ARRAY_LEN(GO_BUILTINS)},
    [YALTE_LANG_RUST] = {SCAN_CODE, CODE_COMMON, RUST_KEYWORDS,
                         ARRAY_LEN(RUST_KEYWORDS), RUST_TYPES,
                         ARRAY_LEN(RUST_TYPES), NULL, 0},
    [YALTE_LANG_ZIG] = {SCAN_CODE, CODE_COMMON, ZIG_KEYWORDS,
                        ARRAY_LEN(ZIG_KEYWORDS), ZIG_TYPES, ARRAY_LEN(ZIG_TYPES),
                        NULL, 0},
    [YALTE_LANG_DART] = {SCAN_CODE, CODE_COMMON | F_BACKTICK, DART_KEYWORDS,
                         ARRAY_LEN(DART_KEYWORDS), DART_TYPES,
                         ARRAY_LEN(DART_TYPES), NULL, 0},
    [YALTE_LANG_SWIFT] = {SCAN_CODE, CODE_COMMON, SWIFT_KEYWORDS,
                          ARRAY_LEN(SWIFT_KEYWORDS), SWIFT_TYPES,
                          ARRAY_LEN(SWIFT_TYPES), NULL, 0},
    [YALTE_LANG_KOTLIN] = {SCAN_CODE, CODE_COMMON | F_BACKTICK, KOTLIN_KEYWORDS,
                           ARRAY_LEN(KOTLIN_KEYWORDS), KOTLIN_TYPES,
                           ARRAY_LEN(KOTLIN_TYPES), NULL, 0},
    [YALTE_LANG_SCALA] = {SCAN_CODE, CODE_COMMON | F_BACKTICK, SCALA_KEYWORDS,
                          ARRAY_LEN(SCALA_KEYWORDS), SCALA_TYPES,
                          ARRAY_LEN(SCALA_TYPES), NULL, 0},
    [YALTE_LANG_PYTHON] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                           | F_DOUBLE_QUOTE | F_TRIPLE_QUOTES
                           | F_MULTILINE_STRINGS, PY_KEYWORDS,
                           ARRAY_LEN(PY_KEYWORDS), PY_TYPES, ARRAY_LEN(PY_TYPES),
                           NULL, 0},
    [YALTE_LANG_RUBY] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                         | F_DOUBLE_QUOTE | F_BACKTICK | F_MULTILINE_STRINGS
                         | F_VAR_DOLLAR | F_VAR_AT, RUBY_KEYWORDS,
                         ARRAY_LEN(RUBY_KEYWORDS), RUBY_TYPES,
                         ARRAY_LEN(RUBY_TYPES), NULL, 0},
    [YALTE_LANG_PERL] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                         | F_DOUBLE_QUOTE | F_BACKTICK | F_MULTILINE_STRINGS
                         | F_VAR_DOLLAR | F_VAR_AT, PERL_KEYWORDS,
                         ARRAY_LEN(PERL_KEYWORDS), NULL, 0, NULL, 0},
    [YALTE_LANG_LUA] = {SCAN_CODE, F_DASH_COMMENT | F_LUA_BLOCK
                        | F_SINGLE_QUOTE | F_DOUBLE_QUOTE, LUA_KEYWORDS,
                        ARRAY_LEN(LUA_KEYWORDS), NULL, 0, NULL, 0},
    [YALTE_LANG_PHP] = {SCAN_CODE, CODE_COMMON | F_HASH_COMMENT
                        | F_MULTILINE_STRINGS | F_VAR_DOLLAR, PHP_KEYWORDS,
                        ARRAY_LEN(PHP_KEYWORDS), PHP_TYPES, ARRAY_LEN(PHP_TYPES),
                        NULL, 0},
    [YALTE_LANG_SHELL] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                          | F_DOUBLE_QUOTE | F_BACKTICK | F_MULTILINE_STRINGS
                          | F_VAR_DOLLAR, SHELL_KEYWORDS, ARRAY_LEN(SHELL_KEYWORDS),
                          NULL, 0, NULL, 0},
    [YALTE_LANG_POWERSHELL] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                               | F_DOUBLE_QUOTE | F_MULTILINE_STRINGS
                               | F_VAR_DOLLAR, POWERSHELL_KEYWORDS,
                               ARRAY_LEN(POWERSHELL_KEYWORDS), POWERSHELL_TYPES,
                               ARRAY_LEN(POWERSHELL_TYPES), NULL, 0},
    [YALTE_LANG_SQL] = {SCAN_CODE, F_DASH_COMMENT | F_C_BLOCK | F_SINGLE_QUOTE
                        | F_DOUBLE_QUOTE | F_CASE_INSENSITIVE | F_VAR_DOLLAR,
                        SQL_KEYWORDS, ARRAY_LEN(SQL_KEYWORDS), SQL_TYPES,
                        ARRAY_LEN(SQL_TYPES), SQL_BUILTINS,
                        ARRAY_LEN(SQL_BUILTINS)},
    [YALTE_LANG_JSON] = {SCAN_CODE, F_DOUBLE_QUOTE | F_SLASH_COMMENT
                         | F_C_BLOCK, JSON_KEYWORDS, ARRAY_LEN(JSON_KEYWORDS),
                         NULL, 0, NULL, 0},
    [YALTE_LANG_YAML] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                         | F_DOUBLE_QUOTE | F_KEY_COLON, YAML_KEYWORDS,
                         ARRAY_LEN(YAML_KEYWORDS), NULL, 0, NULL, 0},
    [YALTE_LANG_TOML] = {SCAN_CODE, F_HASH_COMMENT | F_SINGLE_QUOTE
                         | F_DOUBLE_QUOTE | F_TRIPLE_QUOTES | F_KEY_EQUALS
                         | F_SECTIONS, TOML_KEYWORDS, ARRAY_LEN(TOML_KEYWORDS),
                         NULL, 0, NULL, 0},
    [YALTE_LANG_INI] = {SCAN_CODE, F_HASH_COMMENT | F_SEMICOLON_COMMENT
                        | F_SINGLE_QUOTE | F_DOUBLE_QUOTE | F_KEY_EQUALS
                        | F_SECTIONS, INI_KEYWORDS, ARRAY_LEN(INI_KEYWORDS), NULL,
                        0, NULL, 0},
    [YALTE_LANG_HTML] = {SCAN_MARKUP, 0, NULL, 0, NULL, 0, NULL, 0},
    [YALTE_LANG_XML] = {SCAN_MARKUP, 0, NULL, 0, NULL, 0, NULL, 0},
    [YALTE_LANG_CSS] = {SCAN_CODE, F_C_BLOCK | F_SINGLE_QUOTE | F_DOUBLE_QUOTE
                        | F_DECL_KEY | F_HASH_COLOR | F_AT_KEYWORD,
                        CSS_KEYWORDS, ARRAY_LEN(CSS_KEYWORDS), NULL, 0, NULL, 0},
    [YALTE_LANG_MARKDOWN] = {SCAN_MARKDOWN, 0, NULL, 0, NULL, 0, NULL, 0},
    [YALTE_LANG_SNIPPET] = {SCAN_SNIPPET, 0, NULL, 0, NULL, 0, NULL, 0},
};

/* ---------- helpers ---------- */

static bool is_ident_start(unsigned char c) {
    return isalpha(c) || c == '_';
}

static bool is_ident_char(unsigned char c) {
    return isalnum(c) || c == '_';
}

static bool is_number_char(unsigned char c) {
    return isalnum(c) || c == '.' || c == '_' || c == '\'';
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

typedef struct {
    uint16_t *slots;
    uint16_t cap;
    uint16_t count;
    bool ignore_case;
} word_table_t;

typedef struct {
    word_table_t keywords;
    word_table_t types;
    word_table_t builtins;
} profile_words_t;

static profile_words_t profile_words[YALTE_LANG_COUNT];

static uint32_t word_hash(const char *word, bool ignore_case) {
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)word; *p != 0; p++) {
        unsigned char c = ignore_case ? (unsigned char)tolower(*p) : *p;
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static bool word_table_build(word_table_t *table, const char *const *list,
                             size_t count, bool ignore_case) {
    if (count == 0 || count >= UINT16_MAX) {
        return false;
    }
    size_t cap = 2;
    while (cap < count * 2) {
        cap *= 2;
    }
    uint16_t *slots = calloc(cap, sizeof(*slots));
    if (slots == NULL) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        size_t slot = word_hash(list[i], ignore_case) & (cap - 1);
        while (slots[slot] != 0) {
            slot = (slot + 1) & (cap - 1);
        }
        slots[slot] = (uint16_t)(i + 1);
    }
    table->slots = slots;
    table->cap = (uint16_t)cap;
    table->count = (uint16_t)count;
    table->ignore_case = ignore_case;
    return true;
}

static bool in_list(const char *word, const char *const *list, size_t count,
                    bool ignore_case, word_table_t *table) {
    if (count == 0) {
        return false;
    }
    if (table->slots == NULL) {
        if (!word_table_build(table, list, count, ignore_case)) {
            for (size_t i = 0; i < count; i++) {
                if (ignore_case ? ci_equals(word, list[i])
                                : strcmp(word, list[i]) == 0) {
                    return true;
                }
            }
            return false;
        }
    }
    if (table->count != count || table->ignore_case != ignore_case) {
        for (size_t i = 0; i < count; i++) {
            if (ignore_case ? ci_equals(word, list[i])
                            : strcmp(word, list[i]) == 0) {
                return true;
            }
        }
        return false;
    }
    size_t mask = (size_t)table->cap - 1;
    size_t slot = word_hash(word, ignore_case) & mask;
    for (size_t probes = 0; probes < (size_t)table->cap; probes++) {
        uint16_t entry = table->slots[slot];
        if (entry == 0) {
            return false;
        }
        const char *candidate = list[entry - 1];
        if (ignore_case ? ci_equals(word, candidate)
                        : strcmp(word, candidate) == 0) {
            return true;
        }
        slot = (slot + 1) & mask;
    }
    return false;
}

static void add_span(document_t *doc, int line, size_t start, size_t end,
                     highlight_kind_t kind) {
    if (doc == NULL || end <= start) {
        return;
    }
    highlight_layer_add_kind(&doc->syntax, line, start, end, kind);
}

static size_t find_close(const char *text, size_t len, size_t start,
                         const char *close, bool *found) {
    size_t clen = strlen(close);
    *found = false;
    if (clen == 0 || start >= len || len - start < clen) {
        return len;
    }
    for (size_t i = start; i + clen <= len; i++) {
        if (memcmp(text + i, close, clen) == 0) {
            *found = true;
            return i + clen;
        }
    }
    return len;
}

static size_t scan_quoted(const char *text, size_t len, size_t start,
                          char quote, bool triple, bool *closed) {
    *closed = false;
    size_t i = start;
    while (i < len) {
        if (text[i] == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (triple) {
            if (i + 2 < len && text[i] == quote && text[i + 1] == quote &&
                text[i + 2] == quote) {
                *closed = true;
                return i + 3;
            }
        } else if (text[i] == quote) {
            *closed = true;
            return i + 1;
        }
        i++;
    }
    return len;
}

static void start_block_comment(document_t *doc, int line, const char *text,
                                size_t len, size_t start, size_t open_len,
                                const char *close, size_t *i,
                                syntax_state_t *state) {
    bool found = false;
    size_t end = find_close(text, len, start + open_len, close, &found);
    add_span(doc, line, start, end, HL_KIND_SYNTAX_COMMENT);
    if (found) {
        *i = end;
    } else {
        state->block_close = close;
        *i = len;
    }
}

static bool consume_continued_block(document_t *doc, int line,
                                    const char *text, size_t len,
                                    syntax_state_t *state, size_t *i) {
    if (state->block_close == NULL) {
        return false;
    }
    bool found = false;
    size_t end = find_close(text, len, 0, state->block_close, &found);
    add_span(doc, line, 0, end, HL_KIND_SYNTAX_COMMENT);
    if (found) {
        state->block_close = NULL;
        *i = end;
        return false;
    }
    *i = len;
    return true;
}

static size_t scan_variable(const char *text, size_t len, size_t start,
                            bool allow_braces) {
    size_t i = start + 1;
    if (i >= len) {
        return start + 1;
    }
    if (allow_braces && text[i] == '{') {
        i++;
        while (i < len && text[i] != '}') {
            i++;
        }
        if (i < len) {
            i++;
        }
        return i;
    }
    if (isdigit((unsigned char)text[i])) {
        while (i < len && isdigit((unsigned char)text[i])) {
            i++;
        }
        return i;
    }
    if (strchr("@*#?$!-", text[i]) != NULL) {
        return i + 1;
    }
    while (i < len && (is_ident_char((unsigned char)text[i]) ||
                       text[i] == ':')) {
        i++;
    }
    return i > start + 1 ? i : start + 1;
}

static size_t scan_key_prefix(const char *text, size_t len, unsigned flags,
                              size_t *start_out, size_t *end_out,
                              char *sep_out) {
    *start_out = 0;
    *end_out = 0;
    if (!(flags & (F_KEY_COLON | F_KEY_EQUALS))) {
        return 0;
    }
    size_t p = 0;
    while (p < len && isspace((unsigned char)text[p])) {
        p++;
    }
    if (p >= len) {
        return 0;
    }
    if ((flags & F_KEY_COLON) && text[p] == '-' && p + 1 < len &&
        isspace((unsigned char)text[p + 1])) {
        p++;
        while (p < len && isspace((unsigned char)text[p])) {
            p++;
        }
    }
    if (p >= len || text[p] == '#' || text[p] == ';' || text[p] == '@') {
        return 0;
    }
    if (text[p] == '/' && p + 1 < len && text[p + 1] == '/') {
        return 0;
    }
    if (text[p] == '-' && p + 1 < len && text[p + 1] == '-') {
        return 0;
    }
    char sep = (flags & F_KEY_COLON) ? ':' : '=';
    size_t q = p;
    while (q < len && text[q] != sep && text[q] != '\n') {
        if (text[q] == '(' || text[q] == '{') {
            return 0;
        }
        q++;
    }
    if (q >= len || text[q] != sep) {
        return 0;
    }
    size_t e = q;
    while (e > p && isspace((unsigned char)text[e - 1])) {
        e--;
    }
    if (e <= p) {
        return 0;
    }
    *start_out = p;
    *end_out = e;
    if (sep_out != NULL) {
        *sep_out = sep;
    }
    return e;
}

/* ---------- code scanner ---------- */

static void highlight_code_line(document_t *doc, int line, const line_t *ln,
                                const lex_profile_t *profile,
                                syntax_state_t *state) {
    const char *text = ln->text;
    size_t flags = profile->flags;
    size_t len = ln->len;
    if (len == 0) {
        return;
    }
    size_t i = 0;
    bool after_def = false;
    bool after_class = false;

    if (consume_continued_block(doc, line, text, len, state, &i)) {
        return;
    }
    if (state->quote != 0) {
        bool closed = false;
        size_t end = scan_quoted(text, len, 0, state->quote,
                                 state->triple_quote, &closed);
        add_span(doc, line, 0, end, HL_KIND_SYNTAX_STRING);
        if (!closed) {
            return;
        }
        state->quote = 0;
        state->triple_quote = false;
        i = end;
    }

    size_t key_start = 0;
    size_t key_end = 0;
    bool has_key = false;
    if (i == 0) {
        if ((flags & F_SECTIONS) && len > 0) {
            size_t p = 0;
            while (p < len && isspace((unsigned char)text[p])) {
                p++;
            }
            if (p < len && text[p] == '[') {
                size_t q = p + 1;
                while (q < len && text[q] != ']') {
                    q++;
                }
                if (q < len) {
                    add_span(doc, line, p, q + 1, HL_KIND_SYNTAX_TYPE);
                    i = q + 1;
                }
            }
        }
        if (i == 0) {
            scan_key_prefix(text, len, (unsigned)flags, &key_start, &key_end,
                            NULL);
            has_key = key_end > key_start;
            if (has_key) {
                add_span(doc, line, key_start, key_end, HL_KIND_SYNTAX_TYPE);
            }
        }
    }

    while (i < len) {
        if (has_key && i >= key_start && i < key_end) {
            i = key_end;
            continue;
        }
        unsigned char c = (unsigned char)text[i];

        if (c == '(' || c == '[' || c == '{') {
            int depth = state->bracket_depth;
            highlight_kind_t kind = (highlight_kind_t)(
                HL_KIND_SYNTAX_BRACKET_1 + (depth % 3));
            add_span(doc, line, i, i + 1, kind);
            if (state->bracket_depth < 1000000) {
                state->bracket_depth++;
            }
            after_def = false;
            after_class = false;
            i++;
            continue;
        }
        if (c == ')' || c == ']' || c == '}') {
            if (state->bracket_depth > 0) {
                state->bracket_depth--;
            }
            int depth = state->bracket_depth;
            highlight_kind_t kind = (highlight_kind_t)(
                HL_KIND_SYNTAX_BRACKET_1 + (depth % 3));
            add_span(doc, line, i, i + 1, kind);
            after_def = false;
            after_class = false;
            i++;
            continue;
        }

        if ((flags & F_C_BLOCK) && c == '/' && i + 1 < len &&
            text[i + 1] == '*') {
            start_block_comment(doc, line, text, len, i, 2, "*/", &i, state);
            continue;
        }
        if ((flags & F_LUA_BLOCK) && c == '-' && i + 3 < len &&
            text[i + 1] == '-' && text[i + 2] == '[' && text[i + 3] == '[') {
            start_block_comment(doc, line, text, len, i, 4, "]]", &i, state);
            continue;
        }
        if ((flags & F_SLASH_COMMENT) && c == '/' && i + 1 < len &&
            text[i + 1] == '/') {
            add_span(doc, line, i, len, HL_KIND_SYNTAX_COMMENT);
            break;
        }
        if ((flags & F_HASH_COMMENT) && c == '#') {
            add_span(doc, line, i, len, HL_KIND_SYNTAX_COMMENT);
            break;
        }
        if ((flags & F_DASH_COMMENT) && c == '-' && i + 1 < len &&
            text[i + 1] == '-') {
            add_span(doc, line, i, len, HL_KIND_SYNTAX_COMMENT);
            break;
        }
        if ((flags & F_SEMICOLON_COMMENT) && c == ';') {
            add_span(doc, line, i, len, HL_KIND_SYNTAX_COMMENT);
            break;
        }
        if ((flags & F_PREPROCESSOR) && c == '#' &&
            (i == 0 || isspace((unsigned char)text[i - 1]))) {
            size_t pos = i + 1;
            while (pos < len && isspace((unsigned char)text[pos])) {
                pos++;
            }
            size_t word_start = pos;
            while (pos < len && is_ident_char((unsigned char)text[pos])) {
                pos++;
            }
            if (pos > word_start) {
                add_span(doc, line, i, pos, HL_KIND_SYNTAX_KEYWORD);
                size_t wlen = pos - word_start;
                bool is_include =
                    (wlen == 7 &&
                     memcmp(text + word_start, "include", 7) == 0) ||
                    (wlen == 12 &&
                     memcmp(text + word_start, "include_next", 12) == 0) ||
                    (wlen == 5 &&
                     memcmp(text + word_start, "embed", 5) == 0);
                if (is_include) {
                    size_t arg = pos;
                    while (arg < len &&
                           isspace((unsigned char)text[arg])) {
                        arg++;
                    }
                    if (arg < len && text[arg] == '<') {
                        size_t end = arg + 1;
                        while (end < len && text[end] != '>') {
                            end++;
                        }
                        if (end < len) {
                            end++;
                        }
                        add_span(doc, line, arg, end, HL_KIND_SYNTAX_STRING);
                        i = end;
                        continue;
                    }
                }
                i = pos;
                continue;
            }
        }
        bool string_start = ((c == '\'' && (flags & F_SINGLE_QUOTE)) ||
                             (c == '"' && (flags & F_DOUBLE_QUOTE)) ||
                             (c == '`' && (flags & F_BACKTICK)));
        if (string_start) {
            bool triple = (flags & F_TRIPLE_QUOTES) && c != '`' &&
                          i + 2 < len && text[i + 1] == (char)c &&
                          text[i + 2] == (char)c;
            bool closed = false;
            size_t start = i + (triple ? 3 : 1);
            size_t end = scan_quoted(text, len, start, (char)c, triple,
                                     &closed);
            add_span(doc, line, i, end, HL_KIND_SYNTAX_STRING);
            if (!closed &&
                (triple || (flags & F_MULTILINE_STRINGS))) {
                state->quote = (char)c;
                state->triple_quote = triple;
                break;
            }
            i = end;
            continue;
        }
        if ((flags & F_VAR_DOLLAR) && c == '$') {
            size_t end = scan_variable(text, len, i, true);
            if (end > i + 1) {
                add_span(doc, line, i, end, HL_KIND_SYNTAX_VARIABLE);
            }
            i = end > i ? end : i + 1;
            continue;
        }
        if ((flags & F_VAR_AT) && (c == '@' || c == '%')) {
            size_t pos = i + 1;
            if (c == '@' && pos < len && text[pos] == '@') {
                pos++;
            }
            while (pos < len && is_ident_char((unsigned char)text[pos])) {
                pos++;
            }
            if (pos > i + 1) {
                add_span(doc, line, i, pos, HL_KIND_SYNTAX_VARIABLE);
                i = pos;
                continue;
            }
        }
        if ((flags & F_AT_KEYWORD) && c == '@') {
            size_t start = i;
            size_t pos = i + 1;
            while (pos < len &&
                   (is_ident_char((unsigned char)text[pos]) ||
                    text[pos] == '-')) {
                pos++;
            }
            if (pos > start + 1) {
                add_span(doc, line, start, pos, HL_KIND_SYNTAX_KEYWORD);
                i = pos;
                continue;
            }
        }
        if ((flags & F_HASH_COLOR) && c == '#') {
            size_t start = i;
            size_t pos = i + 1;
            while (pos < len &&
                   (is_ident_char((unsigned char)text[pos]) ||
                    text[pos] == '-')) {
                pos++;
            }
            if (pos > start + 1) {
                add_span(doc, line, start, pos, HL_KIND_SYNTAX_NUMBER);
                i = pos;
                continue;
            }
        }
        if (isdigit(c)) {
            size_t start = i;
            while (i < len && is_number_char((unsigned char)text[i])) {
                i++;
            }
            add_span(doc, line, start, i, HL_KIND_SYNTAX_NUMBER);
            continue;
        }
        if (is_ident_start(c)) {
            size_t start = i;
            while (i < len && is_ident_char((unsigned char)text[i])) {
                i++;
            }
            size_t wlen = i - start;
            char word[64];
            if (wlen < sizeof(word)) {
                memcpy(word, text + start, wlen);
                word[wlen] = '\0';
                bool icase = (flags & F_CASE_INSENSITIVE) != 0;
                profile_words_t *words = &profile_words[state->lang];
                if (flags & F_DECL_KEY) {
                    size_t look = i;
                    while (look < len &&
                           isspace((unsigned char)text[look])) {
                        look++;
                    }
                    if (look < len && text[look] == ':') {
                        add_span(doc, line, start, i, HL_KIND_SYNTAX_TYPE);
                        continue;
                    }
                }
                highlight_kind_t kind = HL_KIND_NONE;
                if (in_list(word, profile->types, profile->type_count, icase,
                            &words->types)) {
                    kind = HL_KIND_SYNTAX_TYPE;
                } else if (in_list(word, profile->keywords,
                                   profile->keyword_count, icase,
                                   &words->keywords)) {
                    kind = HL_KIND_SYNTAX_KEYWORD;
                } else if (in_list(word, profile->builtins,
                                   profile->builtin_count, icase,
                                   &words->builtins)) {
                    kind = HL_KIND_SYNTAX_FUNCTION;
                }
                if (kind != HL_KIND_NONE) {
                    add_span(doc, line, start, i, kind);
                    if (state->lang == YALTE_LANG_PYTHON) {
                        after_def = strcmp(word, "def") == 0;
                        after_class = strcmp(word, "class") == 0;
                    }
                    continue;
                }
                if (state->lang == YALTE_LANG_PYTHON && after_def) {
                    add_span(doc, line, start, i, HL_KIND_SYNTAX_FUNCTION);
                    after_def = false;
                    after_class = false;
                    continue;
                }
                if (state->lang == YALTE_LANG_PYTHON && after_class) {
                    add_span(doc, line, start, i, HL_KIND_SYNTAX_TYPE);
                    after_def = false;
                    after_class = false;
                    continue;
                }
                size_t look = i;
                while (look < len && isspace((unsigned char)text[look])) {
                    look++;
                }
                if (look < len && text[look] == '(') {
                    add_span(doc, line, start, i, HL_KIND_SYNTAX_FUNCTION);
                }
            }
            continue;
        }
        if (isspace(c)) {
            i++;
            continue;
        }
        after_def = false;
        after_class = false;
        i++;
    }
}

/* ---------- markup scanner ---------- */

static bool is_tag_char(unsigned char c) {
    return isalnum(c) || c == '_' || c == '-' || c == ':' || c == '.';
}

static void highlight_markup_line(document_t *doc, int line, const line_t *ln,
                                  syntax_state_t *state) {
    const char *text = ln->text;
    size_t len = ln->len;
    if (len == 0) {
        return;
    }
    size_t i = 0;
    if (consume_continued_block(doc, line, text, len, state, &i)) {
        return;
    }
    while (i < len) {
        if (i + 3 < len && memcmp(text + i, "<!--", 4) == 0) {
            start_block_comment(doc, line, text, len, i, 4, "-->", &i, state);
            continue;
        }
        if (text[i] == '<') {
            size_t start = i;
            if (i + 1 < len && (text[i + 1] == '!' || text[i + 1] == '?')) {
                size_t pos = i + 2;
                while (pos < len && text[pos] != '>') {
                    pos++;
                }
                if (pos < len) {
                    pos++;
                }
                add_span(doc, line, start, pos, HL_KIND_SYNTAX_KEYWORD);
                i = pos;
                continue;
            }
            size_t pos = i + 1;
            if (pos < len && text[pos] == '/') {
                pos++;
            }
            size_t name_start = pos;
            while (pos < len && is_tag_char((unsigned char)text[pos])) {
                pos++;
            }
            if (pos > name_start) {
                add_span(doc, line, name_start, pos, HL_KIND_SYNTAX_KEYWORD);
                i = pos;
            } else {
                i++;
                continue;
            }
            while (i < len && text[i] != '>') {
                if (isspace((unsigned char)text[i]) || text[i] == '/') {
                    i++;
                    continue;
                }
                if (text[i] == '"' || text[i] == '\'') {
                    bool closed = false;
                    size_t end = scan_quoted(text, len, i + 1, text[i], false,
                                             &closed);
                    add_span(doc, line, i, end, HL_KIND_SYNTAX_STRING);
                    i = end;
                    continue;
                }
                if (is_tag_char((unsigned char)text[i])) {
                    size_t a = i;
                    while (i < len && is_tag_char((unsigned char)text[i])) {
                        i++;
                    }
                    add_span(doc, line, a, i, HL_KIND_SYNTAX_TYPE);
                    continue;
                }
                i++;
            }
            if (i < len && text[i] == '>') {
                i++;
            }
            continue;
        }
        if (text[i] == '&') {
            size_t pos = i + 1;
            while (pos < len && text[pos] != ';' && pos - i <= 12) {
                pos++;
            }
            if (pos < len && text[pos] == ';') {
                add_span(doc, line, i, pos + 1, HL_KIND_SYNTAX_VARIABLE);
                i = pos + 1;
                continue;
            }
        }
        i++;
    }
}

/* ---------- markdown scanner ---------- */

static void highlight_markdown_line(document_t *doc, int line,
                                    const line_t *ln, syntax_state_t *state) {
    const char *text = ln->text;
    size_t len = ln->len;
    if (len == 0) {
        return;
    }
    size_t p = 0;
    while (p < len && (text[p] == ' ' || text[p] == '\t')) {
        p++;
    }
    bool starts_fence = len - p >= 3 &&
        ((text[p] == '`' && text[p + 1] == '`' && text[p + 2] == '`') ||
         (text[p] == '~' && text[p + 1] == '~' && text[p + 2] == '~'));
    if (state->fence) {
        add_span(doc, line, 0, len, HL_KIND_SYNTAX_STRING);
        if (starts_fence) {
            state->fence = false;
        }
        return;
    }
    if (starts_fence) {
        add_span(doc, line, 0, len, HL_KIND_SYNTAX_STRING);
        state->fence = true;
        return;
    }
    if (p < len && text[p] == '#') {
        size_t q = p;
        while (q < len && text[q] == '#') {
            q++;
        }
        if (q < len && text[q] == ' ') {
            add_span(doc, line, p, len, HL_KIND_SYNTAX_KEYWORD);
            return;
        }
    }
    if (p < len && text[p] == '>') {
        add_span(doc, line, p, len, HL_KIND_SYNTAX_COMMENT);
        return;
    }
    if (p + 1 < len && (text[p] == '-' || text[p] == '*' || text[p] == '+') &&
        text[p + 1] == ' ') {
        add_span(doc, line, p, p + 1, HL_KIND_SYNTAX_KEYWORD);
        p += 2;
    } else {
        size_t q = p;
        while (q < len && isdigit((unsigned char)text[q])) {
            q++;
        }
        if (q > p && q + 1 < len && (text[q] == '.' || text[q] == ')') &&
            text[q + 1] == ' ') {
            add_span(doc, line, p, q + 1, HL_KIND_SYNTAX_KEYWORD);
            p = q + 2;
        }
    }
    for (size_t i = p; i < len; i++) {
        if (text[i] == '`') {
            size_t q = i + 1;
            while (q < len && text[q] != '`') {
                q++;
            }
            if (q < len) {
                add_span(doc, line, i, q + 1, HL_KIND_SYNTAX_STRING);
                i = q;
            }
        }
    }
}

typedef struct {
    language_id_t language;
    size_t line_count;
    size_t span_count;
    size_t cap;
    uint64_t *hashes;
    syntax_state_t *states;
} syntax_cache_t;

void syntax_free_cache(document_t *doc) {
    if (doc == NULL || doc->syntax_cache == NULL) {
        return;
    }
    syntax_cache_t *cache = doc->syntax_cache;
    free(cache->hashes);
    free(cache->states);
    free(cache);
    doc->syntax_cache = NULL;
}

static uint64_t line_hash(const line_t *line) {
    uint64_t h = 1469598103934665603ULL;
    h ^= (uint64_t)line->len;
    h *= 1099511628211ULL;
    for (size_t i = 0; i < line->len; i++) {
        h ^= (unsigned char)line->text[i];
        h *= 1099511628211ULL;
    }
    h ^= (uint64_t)line->len * 0x9e3779b97f4a7c15ULL;
    return h;
}

static syntax_cache_t *syntax_cache_prepare(document_t *doc, size_t need) {
    syntax_cache_t *cache = doc->syntax_cache;
    if (cache == NULL) {
        cache = calloc(1, sizeof(*cache));
        if (cache == NULL) {
            return NULL;
        }
        doc->syntax_cache = cache;
    }
    if (need > cache->cap) {
        size_t cap = need + need / 4 + 16;
        if (cap < 64) {
            cap = 64;
        }
        if (cap < cache->cap) {
            cap = cache->cap;
        }
        uint64_t *hashes = malloc(cap * sizeof(*hashes));
        syntax_state_t *states = malloc(cap * sizeof(*states));
        if (hashes == NULL || states == NULL) {
            free(hashes);
            free(states);
            return cache;
        }
        free(cache->hashes);
        free(cache->states);
        cache->hashes = hashes;
        cache->states = states;
        cache->cap = cap;
    }
    return cache;
}

static void highlight_snippet_line(document_t *doc, int line,
                                   const line_t *ln) {
    const char *text = ln->text;
    size_t len = ln->len;
    for (size_t i = 0; i < len; ) {
        if (text[i] == '\\' && i + 1 < len) {
            add_span(doc, line, i, i + 2, HL_KIND_SYNTAX_STRING);
            i += 2;
            continue;
        }
        if (text[i] == '$') {
            if (i + 1 < len && text[i + 1] == '{') {
                size_t end = i + 2;
                while (end < len && text[end] != '}') end++;
                if (end < len) end++;
                add_span(doc, line, i, end, HL_KIND_SYNTAX_VARIABLE);
                i = end;
                continue;
            }
            if (i + 1 < len && isdigit((unsigned char)text[i + 1])) {
                size_t end = i + 2;
                while (end < len && isdigit((unsigned char)text[end])) end++;
                add_span(doc, line, i, end, HL_KIND_SYNTAX_VARIABLE);
                i = end;
                continue;
            }
        }
        i++;
    }
}

static void scan_syntax_line(document_t *doc, size_t i, const line_t *line,
                             const lex_profile_t *profile,
                             syntax_state_t *state) {
    switch (profile->mode) {
        case SCAN_MARKUP:
            highlight_markup_line(doc, (int)i, line, state);
            break;
        case SCAN_MARKDOWN:
            highlight_markdown_line(doc, (int)i, line, state);
            break;
        case SCAN_SNIPPET:
            highlight_snippet_line(doc, (int)i, line);
            break;
        case SCAN_CODE:
        default:
            highlight_code_line(doc, (int)i, line, profile, state);
            break;
    }
}

static size_t syntax_lower_bound_line(const highlight_span_t *items,
                                      size_t count, int line) {
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (items[mid].line < line) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static bool syntax_state_equal(const syntax_state_t *a,
                               const syntax_state_t *b) {
    return a->lang == b->lang && a->profile == b->profile &&
           a->block_close == b->block_close && a->quote == b->quote &&
           a->triple_quote == b->triple_quote && a->fence == b->fence &&
           a->bracket_depth == b->bracket_depth;
}

static void reverse_span_block(highlight_span_t *items, size_t count) {
    for (size_t i = 0; i < count / 2; i++) {
        highlight_span_t tmp = items[i];
        items[i] = items[count - 1 - i];
        items[count - 1 - i] = tmp;
    }
}

static void swap_span_blocks(highlight_span_t *items, size_t first_len,
                             size_t second_len) {
    if (first_len == 0 || second_len == 0) {
        return;
    }
    reverse_span_block(items, first_len);
    reverse_span_block(items + first_len, second_len);
    reverse_span_block(items, first_len + second_len);
}

void syntax_highlight_document(document_t *doc) {
    if (doc == NULL) {
        return;
    }
    doc->highlights_dirty = false;
    size_t dirty_hint = doc->syntax_dirty_line;
    doc->syntax_dirty_line = (size_t)-1;
    if (!doc->syntax_enabled || doc->language <= YALTE_LANG_PLAIN ||
        doc->language >= YALTE_LANG_COUNT) {
        highlight_layer_clear(&doc->syntax);
        syntax_free_cache(doc);
        return;
    }
    const lex_profile_t *profile = &PROFILES[doc->language];
    size_t new_count = doc->buf.line_count;
    if (new_count == 0) {
        highlight_layer_clear(&doc->syntax);
        syntax_free_cache(doc);
        return;
    }

    syntax_cache_t *cache = syntax_cache_prepare(doc, new_count + 1);
    bool use_cache = cache != NULL && cache->cap >= new_count + 1;
    if (!use_cache) {
        syntax_free_cache(doc);
        cache = NULL;
    }
    size_t old_count = cache != NULL ? cache->line_count : 0;

    size_t first_diff = 0;
    bool cache_matches = use_cache && cache->language == doc->language &&
                         cache->span_count == doc->syntax.count;
    if (cache_matches) {
        size_t common = old_count < new_count ? old_count : new_count;
        size_t i = 0;
        if (dirty_hint != (size_t)-1) {
            i = dirty_hint < common ? dirty_hint : common;
        }
        for (; i < common; i++) {
            line_t *line = buffer_line_at(&doc->buf, (int)i);
            uint64_t h = line != NULL ? line_hash(line) : 0;
            if (h != cache->hashes[i]) {
                break;
            }
        }
        if (i == common && old_count == new_count) {
            doc->syntax_dirty_line = (size_t)-1;
            return;
        }
        first_diff = i == common ? common : i;
    }

    bool reuse_suffix = cache_matches && old_count == new_count;
    size_t old_span_count = doc->syntax.count;
    syntax_state_t state = {
        .lang = (uint8_t)doc->language,
        .profile = profile,
    };
    if (reuse_suffix) {
        highlight_layer_sort(&doc->syntax);
        if (first_diff > 0) {
            state = cache->states[first_diff];
        }
    } else if (first_diff == 0) {
        highlight_layer_clear(&doc->syntax);
        old_span_count = 0;
    } else {
        highlight_layer_sort(&doc->syntax);
        size_t lo = syntax_lower_bound_line(doc->syntax.items,
                                            doc->syntax.count,
                                            (int)first_diff);
        doc->syntax.count = lo;
        old_span_count = lo;
        state = cache->states[first_diff];
    }
    if (cache != NULL) {
        cache->language = doc->language;
    }

    size_t matched_at = SIZE_MAX;
    for (size_t i = first_diff; i < new_count; i++) {
        line_t *line = buffer_line_at(&doc->buf, (int)i);
        if (line == NULL) {
            break;
        }
        uint64_t h = line_hash(line);
        if (reuse_suffix && h == cache->hashes[i] &&
            syntax_state_equal(&state, &cache->states[i])) {
            matched_at = i;
            break;
        }
        if (cache != NULL) {
            cache->states[i] = state;
            cache->hashes[i] = h;
        }
        scan_syntax_line(doc, i, line, profile, &state);
    }

    size_t added = doc->syntax.count - old_span_count;
    highlight_layer_sort_range(&doc->syntax, old_span_count,
                               doc->syntax.count);

    if (reuse_suffix) {
        if (matched_at != SIZE_MAX) {
            size_t prefix_end = syntax_lower_bound_line(
                doc->syntax.items, old_span_count, (int)first_diff);
            size_t suffix_begin = syntax_lower_bound_line(
                doc->syntax.items, old_span_count, (int)matched_at);
            size_t suffix_len = old_span_count - suffix_begin;
            if (added > 0 && suffix_len > 0) {
                swap_span_blocks(doc->syntax.items + suffix_begin,
                                 suffix_len, added);
            }
            size_t tail_start = suffix_begin;
            size_t tail_len = added + suffix_len;
            if (tail_len > 0 && tail_start != prefix_end) {
                memmove(doc->syntax.items + prefix_end,
                        doc->syntax.items + tail_start,
                        tail_len * sizeof(*doc->syntax.items));
            }
            doc->syntax.count = prefix_end + tail_len;
        } else {
            size_t prefix_end = syntax_lower_bound_line(
                doc->syntax.items, old_span_count, (int)first_diff);
            if (added > 0 && prefix_end != old_span_count) {
                memmove(doc->syntax.items + prefix_end,
                        doc->syntax.items + old_span_count,
                        added * sizeof(*doc->syntax.items));
            }
            doc->syntax.count = prefix_end + added;
            if (cache != NULL) {
                cache->states[new_count] = state;
            }
        }
    } else if (cache != NULL) {
        cache->states[new_count] = state;
    }

    if (cache != NULL) {
        cache->line_count = new_count;
        cache->language = doc->language;
    }
    doc->syntax.sorted = true;
    if (cache != NULL) {
        cache->span_count = doc->syntax.count;
    }
}


static size_t syntax_lazy_limit = 5000;

void syntax_set_lazy_threshold(size_t lines) {
    syntax_lazy_limit = lines;
}

size_t syntax_lazy_threshold(void) {
    return syntax_lazy_limit;
}

void syntax_highlight_viewport(document_t *doc, int start_line, int rows) {
    if (doc == NULL) return;
    doc->highlights_dirty = false;
    doc->syntax_dirty_line = (size_t)-1;
    if (!doc->syntax_enabled || doc->language <= YALTE_LANG_PLAIN ||
        doc->language >= YALTE_LANG_COUNT) {
        highlight_layer_clear(&doc->syntax);
        return;
    }
    const lex_profile_t *profile = &PROFILES[doc->language];
    int total = (int)doc->buf.line_count;
    if (total <= 0) {
        highlight_layer_clear(&doc->syntax);
        return;
    }
    int begin = start_line - 40;
    if (begin < 0) begin = 0;
    int end = start_line + rows + 40;
    if (end > total) end = total;
    highlight_layer_clear(&doc->syntax);
    syntax_free_cache(doc);
    syntax_state_t state = {
        .lang = (uint8_t)doc->language,
        .profile = profile,
    };
    for (int i = begin; i < end; i++) {
        line_t *line = buffer_line_at(&doc->buf, i);
        if (line == NULL) break;
        scan_syntax_line(doc, (size_t)i, line, profile, &state);
    }
    highlight_layer_sort(&doc->syntax);
    doc->syntax_view_start = start_line;
    doc->syntax_view_rows = rows;
    doc->syntax_view_valid = true;
}
