/* Colibri SDK -- the colours of program code.

   c_code_line looks at one line and says for every byte what it is: a word of
   the language, a string, a comment ... What carries over to the next line (an
   open comment) is in one number, so an editor only looks again at lines that
   changed.

   There is no code for a single language here: each language is one entry in
   the table (its words, how comments and strings look, a few habits). */
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "colibri.h"

enum { CASELESS = 1,    /* big or small letters are the same (SQL) */
       PREPROC = 2,     /* lines starting with # are orders to the compiler */
       AT = 4,          /* @decorator */
       DOLLAR = 8,      /* $variable */
       CAPITAL = 16,    /* Words with a capital are types */
       KEYS = 32,       /* "name: value" or "name = value": the name is a key */
       SECTIONS = 64,   /* [section] */
       MARKUP = 128,    /* <tag attribute="value"> */
       STYLE = 256,     /* CSS: names before ":" inside { } */
       NESTED = 512,    /* comments may lie in comments */
       LINES = 1024,    /* diff: the first character of a line counts */
       TICK = 2048,     /* ' starts a letter ('a'), but also a name ('static in Rust) */
       BACKSLASH = 4096,/* \command (LaTeX) */
       WORD_HASH = 8192 /* # is a comment only at the start of a word */ };

struct CCodeLang {
    const char *id, *words, *types;
    const char *line1, *line2;          /* comments up to the end of the line */
    const char *open, *close;           /* comments over several lines */
    const char *quotes;                 /* characters that start (and end) a string */
    const char *longs[2];               /* strings over several lines */
    const char *letters;                /* more characters that names may have */
    int how;
};

#define C_WORDS "auto break case const continue default do else enum extern for goto if inline register restrict return sizeof static struct switch typedef union volatile while _Static_assert _Alignas _Atomic _Noreturn true false NULL nullptr"
#define C_TYPES "void char short int long float double signed unsigned bool _Bool size_t ssize_t ptrdiff_t wchar_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t intptr_t uintptr_t FILE va_list"
#define JS_WORDS "async await break case catch class const continue debugger default delete do else export extends finally for from function get if import in instanceof let new of return set static super switch this throw try typeof var void while with yield true false null undefined NaN Infinity"
#define JS_TYPES "Array Boolean Date Error Function JSON Map Math Number Object Promise Proxy RegExp Set String Symbol console document window"

static const CCodeLang langs[] = {
    {"python", "and as assert async await break case class continue def del elif else except finally for from global if import in is lambda match nonlocal not or pass raise return try while with yield True False None self cls",
     "int float str bool bytes list dict set tuple object type range len print open enumerate zip map filter sorted reversed isinstance super Exception ValueError TypeError KeyError IndexError OSError",
     "#", 0, 0, 0, "\"'", {"\"\"\"", "'''"}, "", AT | CAPITAL},
    {"c", C_WORDS, C_TYPES, "//", 0, "/*", "*/", "\"'", {0, 0}, "", PREPROC},
    {"cpp", C_WORDS " alignas alignof and catch class concept const_cast consteval constexpr constinit co_await co_return co_yield decltype delete dynamic_cast explicit export final friend mutable namespace new noexcept not operator or override private protected public reinterpret_cast requires static_cast template this throw try typeid typename using virtual",
     C_TYPES " string vector map set unordered_map pair tuple array optional unique_ptr shared_ptr std String byte word boolean", "//", 0, "/*", "*/", "\"'", {0, 0}, "", PREPROC},
    {"objc", C_WORDS " self super nil YES NO in out id", C_TYPES " NSString NSArray NSDictionary NSObject BOOL CGFloat NSInteger", "//", 0, "/*", "*/", "\"'", {0, 0}, "", PREPROC | AT},
    {"csharp", "abstract as async await base break case catch checked class const continue default delegate do else enum event explicit extern false finally fixed for foreach get goto if implicit in interface internal is lock namespace new null operator out override params private protected public readonly record ref return sealed set sizeof stackalloc static struct switch this throw true try typeof unchecked unsafe using value var virtual volatile when where while yield",
     "bool byte char decimal double dynamic float int long object sbyte short string uint ulong ushort void", "//", 0, "/*", "*/", "\"'", {0, 0}, "", PREPROC | CAPITAL},
    {"java", "abstract assert break case catch class const continue default do else enum exports extends final finally for goto if implements import instanceof interface module native new non-sealed package permits private protected public record requires return sealed static strictfp super switch synchronized this throw throws transient try var volatile while yield true false null",
     "boolean byte char double float int long short void String", "//", 0, "/*", "*/", "\"'", {"\"\"\"", 0}, "", AT | CAPITAL},
    {"kotlin", "abstract actual annotation as break by catch class companion const constructor continue crossinline data do else enum expect external final finally for fun get if import in infix init inline inner interface internal is lateinit noinline object open operator out override package private protected public reified return sealed set super suspend tailrec this throw try typealias val value var vararg when where while true false null",
     "Any Boolean Byte Char Double Float Int Long Short String Unit", "//", 0, "/*", "*/", "\"'", {"\"\"\"", 0}, "", AT | CAPITAL | NESTED},
    {"swift", "actor as associatedtype async await break case catch class continue default defer deinit do else enum extension fallthrough fileprivate final for func get guard if import in indirect infix init inout internal is lazy let mutating nonisolated open operator optional override postfix precedencegroup prefix private protocol public repeat required rethrows return self Self set some static struct subscript super switch throw throws try typealias unowned var weak where while true false nil",
     "Any Array Bool Character Dictionary Double Float Int Optional Set String UInt Void", "//", 0, "/*", "*/", "\"", {"\"\"\"", 0}, "", AT | CAPITAL | NESTED | PREPROC},
    {"dart", "abstract as assert async await break case catch class const continue covariant default deferred do dynamic else enum export extends extension external factory final finally for get if implements import in interface is late library mixin new on operator part required rethrow return sealed set show static super switch sync this throw try typedef var void when while with yield true false null",
     "bool double int num String List Map Set Future Stream Object", "//", 0, "/*", "*/", "\"'", {"\"\"\"", "'''"}, "", AT | CAPITAL},
    {"scala", "abstract case catch class def do else enum extends final finally for given if implicit import lazy match new object override package private protected return sealed super then this throw trait try type using val var while with yield true false null",
     "Any Boolean Byte Char Double Float Int List Long Map Option Seq Set Short String Unit", "//", 0, "/*", "*/", "\"'", {"\"\"\"", 0}, "", AT | CAPITAL | NESTED},
    {"javascript", JS_WORDS, JS_TYPES, "//", 0, "/*", "*/", "\"'", {"`", 0}, "$", AT | CAPITAL},
    {"typescript", JS_WORDS " abstract any as asserts constructor declare enum implements infer interface is keyof module namespace never override private protected public readonly require satisfies type unique unknown",
     JS_TYPES " string number boolean object symbol bigint Record Partial Readonly Pick Omit", "//", 0, "/*", "*/", "\"'", {"`", 0}, "$", AT | CAPITAL},
    {"rust", "as async await break const continue crate dyn else enum extern false fn for if impl in let loop macro_rules match mod move mut pub ref return self Self static struct super trait true type union unsafe use where while",
     "bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize String Vec Option Result Box Rc Arc", "//", 0, "/*", "*/", "\"", {0, 0}, "", CAPITAL | NESTED | TICK},
    {"go", "break case chan const continue default defer else fallthrough for func go goto if import interface map package range return select struct switch type var true false nil iota",
     "any bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 uint32 uint64 uintptr append cap close copy delete len make new panic print println recover", "//", 0, "/*", "*/", "\"'", {"`", 0}, "", 0},
    {"zig", "align allowzero and anyframe anytype asm async await break callconv catch comptime const continue defer else enum errdefer error export extern fn for if inline noalias noinline nosuspend opaque or orelse packed pub resume return struct suspend switch test threadlocal try union unreachable usingnamespace var volatile while true false null undefined",
     "bool void type usize isize u8 u16 u32 u64 u128 i8 i16 i32 i64 i128 f16 f32 f64 f128 anyerror", "//", 0, 0, 0, "\"'", {0, 0}, "", AT | CAPITAL},
    {"php", "abstract and array as break callable case catch class clone const continue declare default do echo else elseif empty enddeclare endfor endforeach endif endswitch endwhile enum extends final finally fn for foreach function global goto if implements include include_once instanceof insteadof interface isset list match namespace new or print private protected public readonly require require_once return static switch throw trait try unset use var while xor yield true false null",
     "int float bool string void mixed object iterable self parent", "//", "#", "/*", "*/", "\"'", {0, 0}, "", DOLLAR | CAPITAL},
    {"ruby", "alias and begin BEGIN break case class def defined do else elsif end END ensure false for if in module next nil not or redo rescue retry return self super then true undef unless until when while yield attr_accessor attr_reader require include puts private",
     "", "#", 0, "=begin", "=end", "\"'", {0, 0}, "?!", AT | DOLLAR | CAPITAL},
    {"perl", "my our local use no package sub return if elsif else unless while until for foreach do last next redo die warn print printf push pop shift keys values each exists delete defined bless ref eq ne lt gt le ge and or not x qw",
     "", "#", 0, "=pod", "=cut", "\"'", {0, 0}, "", DOLLAR | AT},
    {"lua", "and break do else elseif end false for function goto if in local nil not or repeat return then true until while",
     "string table math io os coroutine debug print pairs ipairs type tostring tonumber require", "--", 0, "--[[", "]]", "\"'", {0, 0}, "", 0},
    {"r", "if else repeat while function for in next break TRUE FALSE NULL NA NaN Inf library require return", "c list data.frame matrix factor", "#", 0, 0, 0, "\"'", {0, 0}, ".", 0},
    {"haskell", "case class data default deriving do else foreign if import in infix infixl infixr instance let module newtype of qualified then type where", "", "--", 0, "{-", "-}", "\"", {0, 0}, "'", CAPITAL | NESTED},
    {"shell", "if then else elif fi for while until do done case esac in function select return exit break continue local export readonly declare unset shift set source alias eval exec trap true false",
     "echo printf cd ls cp mv rm mkdir cat grep sed awk find read test sudo chmod chown curl git python3 make tar", "#", 0, 0, 0, "\"'", {0, 0}, "-", DOLLAR | WORD_HASH},
    {"batch", "if else for in do goto call set echo exit rem setlocal endlocal shift pause start not exist defined errorlevel", "cd copy del dir md move ren rd type", "::", "rem ", 0, 0, "\"", {0, 0}, "", CASELESS},
    {"powershell", "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach from function if in param process return switch throw trap try until using while", "",
     "#", 0, "<#", "#>", "\"'", {0, 0}, "-", DOLLAR | CASELESS},
    {"sql", "add all alter and any as asc begin between by cascade case check column commit constraint create cross database default delete desc distinct drop else end except exists foreign from full function grant group having if in index inner insert intersect into is join key left like limit not null offset on or order outer primary procedure references replace returning right rollback select set table then top transaction trigger truncate union unique update using values view when where with",
     "bigint binary bit blob boolean char date datetime decimal double float int integer json numeric real serial smallint text time timestamp tinyint uuid varchar count sum avg min max coalesce", "--", 0, "/*", "*/", "'\"", {0, 0}, "", CASELESS},
    {"html", "", "", 0, 0, "<!--", "-->", "", {0, 0}, "-", MARKUP},
    {"xml", "", "", 0, 0, "<!--", "-->", "", {0, 0}, "-", MARKUP},
    {"css", "important", "", "//", 0, "/*", "*/", "\"'", {0, 0}, "-", STYLE | AT},
    {"json", "true false null", "", "//", 0, "/*", "*/", "\"", {0, 0}, "", KEYS},
    {"yaml", "true false null yes no on off", "", "#", 0, 0, 0, "\"'", {0, 0}, "-./", KEYS | WORD_HASH},
    {"toml", "true false", "", "#", 0, 0, 0, "\"'", {"\"\"\"", "'''"}, "-.", KEYS | SECTIONS},
    {"ini", "true false yes no on off", "", "#", ";", 0, 0, "\"", {0, 0}, "-. ", KEYS | SECTIONS | WORD_HASH},
    {"make", "include define endef ifeq ifneq ifdef ifndef else endif export override", "", "#", 0, 0, 0, "\"'", {0, 0}, "-.%/", DOLLAR | KEYS},
    {"cmake", "if else elseif endif foreach endforeach while endwhile function endfunction macro endmacro set option project include add_executable add_library target_link_libraries target_include_directories find_package install message", "",
     "#", 0, 0, 0, "\"", {0, 0}, "", DOLLAR | CASELESS},
    {"docker", "from run cmd label expose env add copy entrypoint volume user workdir arg onbuild stopsignal healthcheck shell as", "", "#", 0, 0, 0, "\"'", {0, 0}, "", CASELESS | DOLLAR},
    {"asm", "mov lea add sub mul imul div idiv inc dec and or xor not shl shr sar cmp test jmp je jne jz jnz jg jge jl jle ja jb call ret push pop nop int syscall iretq hlt cli sti movb movw movl movq leaq addq subq ldr str b bl bx global section extern db dw dd dq",
     "rax rbx rcx rdx rsi rdi rbp rsp r8 r9 r10 r11 r12 r13 r14 r15 eax ebx ecx edx esi edi ebp esp ax bx cx dx al ah bl cl dl cs ds es fs gs ss", ";", "//", "/*", "*/", "\"'", {0, 0}, ".%", CASELESS},
    {"shader", C_WORDS " in out inout uniform varying attribute layout discard precision highp mediump lowp fragment vertex kernel using namespace",
     C_TYPES " vec2 vec3 vec4 mat2 mat3 mat4 ivec2 ivec3 ivec4 sampler2D samplerCube float2 float3 float4 half half4", "//", 0, "/*", "*/", "\"", {0, 0}, "", PREPROC},
    {"gcode", "G0 G1 G2 G3 G28 G29 G90 G91 G92 M82 M83 M104 M105 M106 M107 M109 M140 M190 M84", "", ";", 0, 0, 0, "\"", {0, 0}, "", 0},
    {"diff", "", "", 0, 0, 0, 0, "", {0, 0}, "", LINES},
    {"latex", "", "", "%", 0, 0, 0, "", {0, 0}, "", BACKSLASH},
};
#define LANGS ((int)(sizeof(langs) / sizeof(langs[0])))

const CCodeLang *c_code_lang(const char *id) {
    for (int i = 0; i < LANGS; i++) if (!strcmp(langs[i].id, id)) return &langs[i];
    return 0;
}

/* What an unfinished line hands to the next one: bits 0-3 what is open, 4-11 how deep
   (comments in comments, or CSS braces), 12-19 the language inside a web page (+ 1) */
enum { IN_NOTHING, IN_COMMENT, IN_LONG0, IN_LONG1, IN_TAG };
#define OPEN(s)  ((s) & 15)
#define DEPTH(s) (((s) >> 4) & 255)
#define INNER(s) (((s) >> 12) & 255)
#define STATE(open, depth, inner) ((open) | (depth) << 4 | (inner) << 12)

static int in_list(const char *list, const char *w, int n, int caseless) {
    for (const char *p = list; *p;) {
        int l = (int)strcspn(p, " ");
        if (l == n && !(caseless ? strncasecmp(p, w, (size_t)n) : strncmp(p, w, (size_t)n))) return 1;
        p += l;
        while (*p == ' ') p++;
    }
    return 0;
}

static int starts(const char *s, int n, int i, const char *what) {
    int l = what ? (int)strlen(what) : 0;
    return l && i + l <= n && !memcmp(s + i, what, (size_t)l);
}
static int starts_word(const CCodeLang *l, const char *s, int n, int i, const char *what) {
    int k = what ? (int)strlen(what) : 0;
    return k && i + k <= n && (l->how & CASELESS ? !strncasecmp(s + i, what, (size_t)k) : !memcmp(s + i, what, (size_t)k));
}
static int in_name(const CCodeLang *l, unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80 || (c && strchr(l->letters, c)); }
static void mark(unsigned char *kind, int a, int b, int k) { if (b > a) memset(kind + a, k, (size_t)(b - a)); }

static int string_end(const char *s, int n, int i, char q) {            /* i: behind the opening quote -> behind the closing one */
    while (i < n && s[i] != q) i += s[i] == '\\' && i + 1 < n ? 2 : 1;
    return i < n ? i + 1 : n;
}

/* One line of plain code, piece by piece: each helper looks at the place i and says 1 when the piece there was its own
   (then i is behind it and kind says what it is) */
typedef struct {
    const CCodeLang *l;
    const char *s;
    int n;
    unsigned char *kind;
    int i, open, depth, first, named;
} Scan;

/* inside a comment over several lines (comments in comments: depth) */
static void in_comment(Scan *x) {
    const CCodeLang *l = x->l;
    int from = x->i;
    while (x->i < x->n) {
        if (starts(x->s, x->n, x->i, l->close)) {
            x->i += (int)strlen(l->close);
            if (x->depth) { x->depth--; continue; }
            x->open = IN_NOTHING;
            break;
        }
        if ((l->how & NESTED) && starts(x->s, x->n, x->i, l->open)) { if (x->depth < 255) x->depth++; x->i += (int)strlen(l->open); continue; }
        x->i++;
    }
    mark(x->kind, from, x->i, C_CODE_COMMENT);
}

/* inside a string over several lines */
static void in_long(Scan *x) {
    const char *end = x->l->longs[x->open - IN_LONG0];
    int from = x->i;
    while (x->i < x->n && !starts(x->s, x->n, x->i, end)) x->i += x->s[x->i] == '\\' && x->i + 1 < x->n ? 2 : 1;
    if (x->i < x->n) { x->i += (int)strlen(end); x->open = IN_NOTHING; }
    mark(x->kind, from, x->i, C_CODE_STRING);
}

/* a comment up to the end of the line: 1 = the line is done */
static int line_comment(Scan *x, unsigned char c) {
    const CCodeLang *l = x->l;
    const char *s = x->s;
    int i = x->i;
    if (starts_word(l, s, x->n, i, l->line1) || starts_word(l, s, x->n, i, l->line2)) {
        int word = !(l->how & WORD_HASH) || !i || isspace((unsigned char)s[i - 1]);
        if ((l->how & STYLE) && i && s[i - 1] == ':') word = 0;                 /* url(http://...) */
        if (word && !((l->how & PREPROC) && c == '#')) { mark(x->kind, i, x->n, C_CODE_COMMENT); return 1; }
    }
    return 0;
}

/* #include, #define ... at the start of a line */
static int preproc(Scan *x, unsigned char c) {
    const char *s = x->s;
    int n = x->n, from = x->i, i = x->i;
    if (!((x->l->how & PREPROC) && c == '#' && x->first)) return 0;
    i++;
    while (i < n && s[i] == ' ') i++;
    while (i < n && isalpha((unsigned char)s[i])) i++;
    mark(x->kind, from, i, C_CODE_PREPROC);
    if (i - from > 7 && !memcmp(s + i - 7, "include", 7)) {                    /* <stdio.h> */
        while (i < n && s[i] == ' ') i++;
        if (i < n && s[i] == '<') { from = i; while (i < n && s[i] != '>') i++; if (i < n) i++; mark(x->kind, from, i, C_CODE_STRING); }
    }
    x->i = i;
    x->first = 0;
    return 1;
}

/* [section] at the start of a line */
static int section(Scan *x, unsigned char c) {
    if (!((x->l->how & SECTIONS) && c == '[' && x->first)) return 0;
    mark(x->kind, x->i, x->n, C_CODE_TYPE);
    while (x->i < x->n && x->s[x->i] != ']') x->i++;
    mark(x->kind, x->i + 1, x->n, 0);
    x->i++;
    x->first = 0;
    return 1;
}

/* the start of a string over several lines (""" ...) */
static int long_start(Scan *x) {
    int k, len;
    for (k = 0; k < 2; k++) if (starts(x->s, x->n, x->i, x->l->longs[k])) break;
    if (k == 2) return 0;
    len = (int)strlen(x->l->longs[k]);
    mark(x->kind, x->i, x->i + len, C_CODE_STRING);
    x->i += len;
    x->open = IN_LONG0 + k;
    x->first = 0;
    return 1;
}

/* "a string" (a key, when ":" or "=" follows) */
static int quoted(Scan *x, unsigned char c) {
    int j, from = x->i;
    if (!(c && strchr(x->l->quotes, c))) return 0;
    x->i = string_end(x->s, x->n, x->i + 1, (char)c);
    for (j = x->i; j < x->n && isspace((unsigned char)x->s[j]); j++) ;
    mark(x->kind, from, x->i, (x->l->how & KEYS) && j < x->n && (x->s[j] == ':' || x->s[j] == '=') ? C_CODE_KEY : C_CODE_STRING);
    x->first = 0;
    return 1;
}

/* 'a' a letter, 'name a name (Rust) */
static int tick(Scan *x, unsigned char c) {
    const char *s = x->s;
    int n = x->n, from = x->i;
    if (!((x->l->how & TICK) && c == '\'')) return 0;
    if (x->i + 2 < n && (s[x->i + 1] == '\\' || s[x->i + 2] == '\'')) { x->i = string_end(s, n, x->i + 1, '\''); mark(x->kind, from, x->i, C_CODE_STRING); }
    else { x->i++; while (x->i < n && in_name(x->l, (unsigned char)s[x->i])) x->i++; mark(x->kind, from, x->i, C_CODE_PREPROC); }
    return 1;
}

/* @decorator */
static int at_name(Scan *x, unsigned char c) {
    int from = x->i;
    if (!((x->l->how & AT) && c == '@')) return 0;
    x->i++;
    while (x->i < x->n && (in_name(x->l, (unsigned char)x->s[x->i]) || x->s[x->i] == '.')) x->i++;
    mark(x->kind, from, x->i, C_CODE_PREPROC);
    x->first = 0;
    return 1;
}

/* \command (LaTeX) */
static int backslash(Scan *x, unsigned char c) {
    int from = x->i;
    if (!((x->l->how & BACKSLASH) && c == '\\')) return 0;
    x->i++;
    if (x->i < x->n && !isalpha((unsigned char)x->s[x->i])) x->i++;
    else while (x->i < x->n && isalpha((unsigned char)x->s[x->i])) x->i++;
    mark(x->kind, from, x->i, C_CODE_KEYWORD);
    return 1;
}

/* $variable, ${name}, $(command) */
static int dollar(Scan *x, unsigned char c) {
    const char *s = x->s;
    int n = x->n, from = x->i, i = x->i;
    char close;
    if (!((x->l->how & DOLLAR) && c == '$' && i + 1 < n)) return 0;
    close = s[i + 1] == '{' ? '}' : s[i + 1] == '(' ? ')' : 0;
    i++;
    if (close) { while (i < n && s[i] != close) i++; if (i < n) i++; }
    else if (isalnum((unsigned char)s[i]) || s[i] == '_') while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '_')) i++;
    else i++;
    mark(x->kind, from, i, C_CODE_VARIABLE);
    x->i = i;
    x->first = 0;
    return 1;
}

/* CSS: braces, #id and .class */
static int css(Scan *x, unsigned char c) {
    int from = x->i;
    if (!(x->l->how & STYLE)) return 0;
    if (c == '{') { if (x->depth < 255) x->depth++; x->i++; return 1; }
    if (c == '}') { if (x->depth) x->depth--; x->i++; return 1; }
    if (c == '#') {
        x->i++;
        while (x->i < x->n && in_name(x->l, (unsigned char)x->s[x->i])) x->i++;
        mark(x->kind, from, x->i, x->depth ? C_CODE_NUMBER : C_CODE_FUNCTION);
        return 1;
    }
    if (c == '.' && !x->depth) { x->i++; while (x->i < x->n && in_name(x->l, (unsigned char)x->s[x->i])) x->i++; mark(x->kind, from, x->i, C_CODE_FUNCTION); return 1; }
    return 0;
}

/* 12, 0x1F, 1.5e-3, 50% */
static int number_at(Scan *x, unsigned char c) {
    const char *s = x->s;
    int n = x->n, from = x->i, i = x->i;
    if (!(isdigit(c) || (c == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1])))) return 0;
    while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '.' || s[i] == '_' || ((s[i] == '+' || s[i] == '-') && (s[i - 1] | 32) == 'e' && !(from + 1 < n && (s[from + 1] | 32) == 'x')))) i++;
    if (i < n && s[i] == '%') i++;
    mark(x->kind, from, i, C_CODE_NUMBER);
    x->i = i;
    x->first = 0;
    return 1;
}

static int brace_after(const char *s, int j, int n) { return memchr(s + j, '{', (size_t)(n - j)) != 0; }   /* CSS: a:hover { is no key */
static int key_lead(unsigned char c) { return c == '-' || c == '{' || c == ','; }

/* a name: a key, a word of the language, a type, a function ... */
static int name_at(Scan *x, unsigned char c) {
    const CCodeLang *l = x->l;
    const char *s = x->s;
    int n = x->n, from = x->i, i = x->i, len, j;
    if (!(in_name(l, c) && c != '-' && c != ' ')) return 0;
    while (i < n && in_name(l, (unsigned char)s[i])) i++;
    if ((l->how & KEYS) && x->first) {                                         /* the key, up to ":" or "=" */
        for (j = i; j < n && isspace((unsigned char)s[j]); j++) ;
        if (j < n && (s[j] == ':' || s[j] == '=' || ((l->how & DOLLAR) && (s[j] == '+' || s[j] == '?')))) { mark(x->kind, from, i, C_CODE_KEY); x->i = i; x->first = 0; return 1; }
    }
    while (i > from && strchr("- ./", s[i - 1])) i--;                        /* not part of the name at its end */
    if (i == from) { x->i = i + 1; return 1; }
    x->i = i;
    len = i - from;
    for (j = i; j < n && isspace((unsigned char)s[j]); j++) ;
    if (in_list(l->words, s + from, len, l->how & CASELESS)) {
        mark(x->kind, from, i, C_CODE_KEYWORD);
        x->named = (len == 3 && (!memcmp(s + from, "def", 3) || !memcmp(s + from, "fun", 3))) || (len == 5 && !memcmp(s + from, "class", 5)) ||
                   (len == 2 && !memcmp(s + from, "fn", 2)) || (len == 4 && !memcmp(s + from, "func", 4)) || (len == 8 && !memcmp(s + from, "function", 8));
        x->first = 0;
        return 1;
    }
    if (in_list(l->types, s + from, len, l->how & CASELESS)) mark(x->kind, from, i, C_CODE_TYPE);
    else if ((l->how & STYLE) && x->depth && j < n && s[j] == ':' && !brace_after(s, j, n)) mark(x->kind, from, i, C_CODE_KEY);
    else if ((l->how & STYLE) && !x->depth) mark(x->kind, from, i, C_CODE_TAG);
    else if (x->named || (j < n && s[j] == '(')) mark(x->kind, from, i, C_CODE_FUNCTION);
    else if ((l->how & CAPITAL) && isupper((unsigned char)s[from])) mark(x->kind, from, i, C_CODE_TYPE);
    x->named = x->first = 0;
    return 1;
}

static int plain_line(const CCodeLang *l, int state, const char *s, int n, unsigned char *kind) {
    Scan x = {l, s, n, kind, 0, OPEN(state), DEPTH(state), 1, 0};
    if (l->how & LINES) {
        int k = !n ? 0 : s[0] == '+' ? C_CODE_STRING : s[0] == '-' ? C_CODE_TAG : s[0] == '@' ? C_CODE_KEYWORD : strchr(" \\", s[0]) ? 0 : C_CODE_COMMENT;
        mark(kind, 0, n, k);
        return 0;
    }
    while (x.i < n) {
        unsigned char c = (unsigned char)s[x.i];
        if (x.open == IN_COMMENT) { in_comment(&x); continue; }
        if (x.open == IN_LONG0 || x.open == IN_LONG1) { in_long(&x); continue; }
        if (isspace(c)) { x.i++; continue; }
        if (starts(s, n, x.i, l->open)) { x.open = IN_COMMENT; if (!(l->how & STYLE)) x.depth = 0; mark(kind, x.i, x.i + (int)strlen(l->open), C_CODE_COMMENT); x.i += (int)strlen(l->open); continue; }
        if (line_comment(&x, c)) return STATE(x.open, x.depth, 0);
        if (preproc(&x, c) || section(&x, c) || long_start(&x) || quoted(&x, c) || tick(&x, c) || at_name(&x, c) || backslash(&x, c) || dollar(&x, c) ||
            css(&x, c) || number_at(&x, c) || name_at(&x, c)) continue;
        if ((l->how & KEYS) && x.first && key_lead(c)) { x.i++; continue; }   /* "- name: value" */
        x.first = 0;
        x.i++;
    }
    return STATE(x.open, x.depth, 0);
}

/* <tag name="value">text</tag>, and in web pages the code inside <script> and <style> */
static int markup_line(const CCodeLang *l, int state, const char *s, int n, unsigned char *kind) {
    int open = OPEN(state), inner = INNER(state), i = 0, opened = 0;
    while (i < n) {
        int from = i;
        if (inner && open != IN_TAG) {                                              /* up to </script> */
            const CCodeLang *in = &langs[inner - 1];
            const char *end = in->how & STYLE ? "</style" : "</script";
            int e = i, sub;
            while (e < n && strncasecmp(s + e, end, strlen(end))) e++;
            sub = plain_line(in, STATE(open, DEPTH(state), 0), s + i, e - i, kind + i);
            if (e >= n) return (sub & 0xFFF) | inner << 12;
            i = e;
            inner = 0; open = IN_NOTHING; state = 0;
            continue;
        }
        if (open == IN_COMMENT) {
            while (i < n && !starts(s, n, i, l->close)) i++;
            if (i < n) { i += (int)strlen(l->close); open = IN_NOTHING; }
            mark(kind, from, i, C_CODE_COMMENT);
            continue;
        }
        if (open == IN_TAG) {
            unsigned char c = (unsigned char)s[i];
            if (c == '>') { mark(kind, i, i + 1, C_CODE_TAG); i++; open = IN_NOTHING; continue; }
            if (c == '"' || c == '\'') { i++; while (i < n && s[i] != (char)c) i++; if (i < n) i++; mark(kind, from, i, C_CODE_STRING); continue; }
            if (in_name(l, c) || c == ':' || c == '@') { while (i < n && (in_name(l, (unsigned char)s[i]) || s[i] == ':' || s[i] == '.' || s[i] == '@')) i++; mark(kind, from, i, from && s[from - 1] == '=' ? C_CODE_STRING : C_CODE_KEY); continue; }
            if (c == '/' || c == '?') mark(kind, i, i + 1, C_CODE_TAG);
            i++;
            continue;
        }
        if (starts(s, n, i, l->open)) { open = IN_COMMENT; continue; }
        if (s[i] == '<' && i + 1 < n && (isalpha((unsigned char)s[i + 1]) || strchr("/!?", s[i + 1]))) {
            int name = i + 1;
            i += 2;
            while (i < n && (in_name(l, (unsigned char)s[i]) || s[i] == ':')) i++;
            mark(kind, from, i, C_CODE_TAG);
            open = IN_TAG;
            opened = 0;
            if (l->id[0] == 'h') {
                if (i - name == 6 && !strncasecmp(s + name, "script", 6)) opened = (int)(c_code_lang("javascript") - langs) + 1;
                if (i - name == 5 && !strncasecmp(s + name, "style", 5)) opened = (int)(c_code_lang("css") - langs) + 1;
            }
            inner = opened;
            continue;
        }
        if (s[i] == '&') {
            int e = i + 1;
            while (e < n && e < i + 10 && (isalnum((unsigned char)s[e]) || s[e] == '#')) e++;
            if (e < n && s[e] == ';') { mark(kind, i, e + 1, C_CODE_NUMBER); i = e + 1; continue; }
        }
        i++;
    }
    return STATE(open, 0, inner);
}

int c_code_line(const CCodeLang *l, int state, const char *text, int n, unsigned char *kind) {
    memset(kind, 0, (size_t)(n > 0 ? n : 0));
    if (!l) return 0;
    return l->how & MARKUP ? markup_line(l, state, text, n, kind) : plain_line(l, state, text, n, kind);
}

CColor c_code_color(int kind) {
    static const CColor light[] = {0, C_RGB(166, 38, 164), C_RGB(0, 112, 150), C_RGB(40, 124, 48), C_RGB(176, 84, 0), C_RGB(128, 134, 146),
                                   C_RGB(36, 92, 214), C_RGB(150, 96, 0), C_RGB(200, 40, 56), C_RGB(26, 98, 168), C_RGB(170, 60, 40)};
    static const CColor dark[] = {0, C_RGB(204, 136, 240), C_RGB(92, 206, 224), C_RGB(152, 206, 124), C_RGB(240, 170, 104), C_RGB(126, 134, 152),
                                  C_RGB(110, 178, 255), C_RGB(232, 196, 110), C_RGB(244, 122, 130), C_RGB(126, 196, 244), C_RGB(240, 150, 130)};
    if (kind <= 0 || kind >= C_CODE_KINDS) return c_theme.text;
    return c_theme.dark ? dark[kind] : light[kind];
}
