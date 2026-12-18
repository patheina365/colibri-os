/* Colibri SDK -- what kind of file is this?

   Two hints, and both count: the first bytes (a PNG always starts the same
   way) and the ending of the name. The bytes win: "photo.png" that is really
   a web page is a web page. Endings decide where the bytes cannot (Python or
   Java: both are just text) and inside ZIP files (docx, 3mf, jar ...).
   Everything is in the two tables below: a new kind of file is one line. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include "colibri.h"

enum { BYTES = 1,       /* has its own first bytes (magics[]): without them it is not this */
       ZIP = 2 };       /* is a ZIP file inside */
typedef struct { CFileType t; const char *ends; int how; } Type;      /* ends: endings, and whole names with a "=" before them */

static const Type types[] = {
    /* pictures */
    {{"png", C_TYPE_IMAGE, "PNG picture"}, "png", BYTES},
    {{"jpeg", C_TYPE_IMAGE, "JPEG picture"}, "jpg jpeg jpe jfif", BYTES},
    {{"gif", C_TYPE_IMAGE, "GIF picture"}, "gif", BYTES},
    {{"bmp", C_TYPE_IMAGE, "BMP picture"}, "bmp dib", BYTES},
    {{"webp", C_TYPE_IMAGE, "WebP picture"}, "webp", BYTES},
    {{"tiff", C_TYPE_IMAGE, "TIFF picture"}, "tif tiff", BYTES},
    {{"ico", C_TYPE_IMAGE, "Icon"}, "ico cur", BYTES},
    {{"heic", C_TYPE_IMAGE, "HEIC picture"}, "heic heif avif", BYTES},
    {{"qoi", C_TYPE_IMAGE, "QOI picture"}, "qoi", BYTES},
    {{"psd", C_TYPE_IMAGE, "Photoshop picture"}, "psd", BYTES},
    {{"svg", C_TYPE_VECTOR, "SVG drawing"}, "svg", 0},
    /* pages */
    {{"pdf", C_TYPE_PDF, "PDF document"}, "pdf", BYTES},
    {{"docx", C_TYPE_OFFICE, "Word document"}, "docx docm dotx", ZIP},
    {{"xlsx", C_TYPE_OFFICE, "Excel table"}, "xlsx xlsm xltx", ZIP},
    {{"pptx", C_TYPE_OFFICE, "PowerPoint slides"}, "pptx pptm ppsx potx", ZIP},
    {{"odt", C_TYPE_OFFICE, "OpenDocument text"}, "odt ott", ZIP},
    {{"ods", C_TYPE_OFFICE, "OpenDocument table"}, "ods", ZIP},
    {{"odp", C_TYPE_OFFICE, "OpenDocument slides"}, "odp", ZIP},
    {{"epub", C_TYPE_OFFICE, "Book (EPUB)"}, "epub", ZIP},
    {{"oldoffice", C_TYPE_DATA, "Old Office document"}, "doc xls ppt msg", BYTES},
    {{"rtf", C_TYPE_OFFICE, "Rich text"}, "rtf", BYTES},
    {{"page", C_TYPE_COLIBRI, "PageBird document"}, "page", 0},
    {{"pbird", C_TYPE_COLIBRI, "PowerBird slides"}, "pbird", 0},
    {{"count", C_TYPE_COLIBRI, "CountBird table"}, "count", 0},
    /* 3D models */
    {{"stl", C_TYPE_MODEL, "3D model (STL)"}, "stl", 0},
    {{"obj", C_TYPE_MODEL, "3D model (OBJ)"}, "obj", 0},
    {{"ply", C_TYPE_MODEL, "3D model (PLY)"}, "ply", BYTES},
    {{"glb", C_TYPE_MODEL, "3D model (glTF)"}, "glb", BYTES},
    {{"gltf", C_TYPE_MODEL, "3D model (glTF)"}, "gltf", 0},
    {{"3mf", C_TYPE_MODEL, "3D model (3MF)"}, "3mf", ZIP},
    /* tables */
    {{"csv", C_TYPE_TABLE, "Table (CSV)"}, "csv", 0},
    {{"tsv", C_TYPE_TABLE, "Table (TSV)"}, "tsv tab", 0},
    /* archives */
    {{"zip", C_TYPE_ARCHIVE, "ZIP archive"}, "zip", ZIP},
    {{"jar", C_TYPE_ARCHIVE, "Java archive"}, "jar war", ZIP},
    {{"apk", C_TYPE_ARCHIVE, "Android app"}, "apk", ZIP},
    {{"tar", C_TYPE_ARCHIVE, "TAR archive"}, "tar", BYTES},
    {{"gz", C_TYPE_ARCHIVE, "GZIP archive"}, "gz tgz", BYTES},
    {{"7z", C_TYPE_DATA, "7-Zip archive"}, "7z", BYTES},
    {{"rar", C_TYPE_DATA, "RAR archive"}, "rar", BYTES},
    {{"xz", C_TYPE_DATA, "XZ archive"}, "xz txz", BYTES},
    {{"bz2", C_TYPE_DATA, "BZIP2 archive"}, "bz2 tbz", BYTES},
    {{"zst", C_TYPE_DATA, "Zstandard archive"}, "zst", BYTES},
    {{"colibri", C_TYPE_PROGRAM, "Colibri installer"}, "colibri", BYTES},
    /* fonts */
    {{"ttf", C_TYPE_FONT, "Font (TrueType)"}, "ttf ttc", BYTES},
    {{"otf", C_TYPE_FONT, "Font (OpenType)"}, "otf", BYTES},
    {{"woff", C_TYPE_FONT, "Font (web)"}, "woff", BYTES},
    {{"woff2", C_TYPE_DATA, "Font (web, WOFF2)"}, "woff2", BYTES},
    /* sound and film */
    {{"wav", C_TYPE_SOUND, "Sound (WAV)"}, "wav", BYTES},
    {{"mp3", C_TYPE_SOUND, "Sound (MP3)"}, "mp3", BYTES},
    {{"flac", C_TYPE_SOUND, "Sound (FLAC)"}, "flac", BYTES},
    {{"ogg", C_TYPE_SOUND, "Sound (Ogg)"}, "ogg oga opus", BYTES},
    {{"midi", C_TYPE_SOUND, "Music notes (MIDI)"}, "mid midi", BYTES},
    {{"m4a", C_TYPE_SOUND, "Sound (MPEG-4)"}, "m4a", BYTES},
    {{"mp4", C_TYPE_FILM, "Film (MPEG-4)"}, "mp4 m4v mov", BYTES},
    {{"mkv", C_TYPE_FILM, "Film (Matroska)"}, "mkv webm", BYTES},
    {{"avi", C_TYPE_FILM, "Film (AVI)"}, "avi", BYTES},
    /* programs */
    {{"elf", C_TYPE_PROGRAM, "Program"}, "app o so", BYTES},
    {{"exe", C_TYPE_PROGRAM, "Windows program"}, "exe dll efi sys", BYTES},
    {{"macho", C_TYPE_PROGRAM, "Mac program"}, "dylib", BYTES},
    {{"class", C_TYPE_PROGRAM, "Java program part"}, "class", BYTES},
    {{"sqlite", C_TYPE_DATA, "SQLite database"}, "sqlite sqlite3 db", BYTES},
    /* text */
    {{"markdown", C_TYPE_MARKDOWN, "Markdown"}, "md markdown mkd", 0},
    {{"text", C_TYPE_TEXT, "Text"}, "txt text log nfo =README =LICENSE =COPYING =CHANGELOG", 0},
    {{"subtitles", C_TYPE_TEXT, "Subtitles"}, "srt vtt sub", 0},
    /* code: the id is the language of c_code_lang (code.c) */
    {{"python", C_TYPE_CODE, "Python"}, "py pyw pyi", 0},
    {{"c", C_TYPE_CODE, "C"}, "c h", 0},
    {{"cpp", C_TYPE_CODE, "C++"}, "cpp cc cxx hpp hh hxx ino inl", 0},
    {{"csharp", C_TYPE_CODE, "C#"}, "cs", 0},
    {{"objc", C_TYPE_CODE, "Objective-C"}, "m mm", 0},
    {{"java", C_TYPE_CODE, "Java"}, "java", 0},
    {{"kotlin", C_TYPE_CODE, "Kotlin"}, "kt kts", 0},
    {{"swift", C_TYPE_CODE, "Swift"}, "swift", 0},
    {{"dart", C_TYPE_CODE, "Dart"}, "dart", 0},
    {{"scala", C_TYPE_CODE, "Scala"}, "scala", 0},
    {{"javascript", C_TYPE_CODE, "JavaScript"}, "js mjs cjs jsx", 0},
    {{"typescript", C_TYPE_CODE, "TypeScript"}, "ts tsx", 0},
    {{"rust", C_TYPE_CODE, "Rust"}, "rs", 0},
    {{"go", C_TYPE_CODE, "Go"}, "go", 0},
    {{"zig", C_TYPE_CODE, "Zig"}, "zig", 0},
    {{"php", C_TYPE_CODE, "PHP"}, "php", 0},
    {{"ruby", C_TYPE_CODE, "Ruby"}, "rb =Rakefile =Gemfile", 0},
    {{"perl", C_TYPE_CODE, "Perl"}, "pl pm", 0},
    {{"lua", C_TYPE_CODE, "Lua"}, "lua", 0},
    {{"r", C_TYPE_CODE, "R"}, "r", 0},
    {{"haskell", C_TYPE_CODE, "Haskell"}, "hs", 0},
    {{"shell", C_TYPE_CODE, "Shell script"}, "sh bash zsh fish command =.bashrc =.zshrc =.profile", 0},
    {{"batch", C_TYPE_CODE, "Windows script"}, "bat cmd", 0},
    {{"powershell", C_TYPE_CODE, "PowerShell script"}, "ps1 psm1", 0},
    {{"sql", C_TYPE_CODE, "SQL"}, "sql", 0},
    {{"html", C_TYPE_CODE, "Web page (HTML)"}, "html htm xhtml", 0},
    {{"xml", C_TYPE_CODE, "XML"}, "xml xsd xsl plist storyboard svgz mtl3 csproj vcxproj", 0},
    {{"css", C_TYPE_CODE, "Style sheet (CSS)"}, "css scss less", 0},
    {{"json", C_TYPE_CODE, "JSON"}, "json json5 jsonc geojson map", 0},
    {{"yaml", C_TYPE_CODE, "YAML"}, "yaml yml", 0},
    {{"toml", C_TYPE_CODE, "TOML"}, "toml =Cargo.lock", 0},
    {{"ini", C_TYPE_CODE, "Settings (INI)"}, "ini cfg conf properties desktop env mtl =.gitconfig =.editorconfig =.gitignore", 0},
    {{"make", C_TYPE_CODE, "Makefile"}, "mk mak =Makefile =makefile =GNUmakefile", 0},
    {{"cmake", C_TYPE_CODE, "CMake"}, "cmake =CMakeLists.txt", 0},
    {{"docker", C_TYPE_CODE, "Dockerfile"}, "dockerfile =Dockerfile", 0},
    {{"asm", C_TYPE_CODE, "Assembler"}, "s asm", 0},
    {{"shader", C_TYPE_CODE, "Shader"}, "glsl vert frag hlsl metal wgsl", 0},
    {{"gcode", C_TYPE_CODE, "G-code (3D printer)"}, "gcode", 0},
    {{"diff", C_TYPE_CODE, "Changes (diff)"}, "diff patch", 0},
    {{"latex", C_TYPE_CODE, "LaTeX"}, "tex sty", 0},
};
#define TYPES ((int)(sizeof(types) / sizeof(types[0])))
static const CFileType unknown_data = {"data", C_TYPE_DATA, "File"};
static const CFileType unknown_text = {"text", C_TYPE_TEXT, "Text"};
static const CFileType empty_file = {"empty", C_TYPE_TEXT, "Empty file"};

/* how files start: "\x" bytes, "?" = any byte; at = where */
static const struct { int at, n; const char *bytes, *id; } magics[] = {
    {0, 8, "\x89PNG\r\n\x1a\n", "png"}, {0, 3, "\xFF\xD8\xFF", "jpeg"}, {0, 4, "GIF8", "gif"},
    {0, 2, "BM", "bmp"}, {0, 12, "RIFF????WEBP", "webp"}, {0, 12, "RIFF????WAVE", "wav"}, {0, 12, "RIFF????AVI ", "avi"},
    {0, 4, "II*\0", "tiff"}, {0, 4, "MM\0*", "tiff"}, {0, 4, "\0\0\1\0", "ico"}, {0, 4, "\0\0\2\0", "ico"},
    {0, 4, "qoif", "qoi"}, {0, 4, "8BPS", "psd"},
    {4, 8, "ftypheic", "heic"}, {4, 8, "ftypheix", "heic"}, {4, 8, "ftypmif1", "heic"}, {4, 8, "ftypavif", "heic"},
    {4, 7, "ftypM4A", "m4a"}, {4, 4, "ftyp", "mp4"}, {0, 4, "\x1A\x45\xDF\xA3", "mkv"},
    {0, 5, "%PDF-", "pdf"}, {0, 5, "{\\rtf", "rtf"}, {0, 8, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", "oldoffice"},
    {0, 4, "glTF", "glb"}, {0, 4, "ply\n", "ply"}, {0, 4, "ply\r", "ply"},
    {0, 4, "PK\3\4", "zip"}, {0, 4, "PK\5\6", "zip"}, {0, 2, "\x1F\x8B", "gz"}, {257, 5, "ustar", "tar"},
    {0, 6, "7z\xBC\xAF\x27\x1C", "7z"}, {0, 4, "Rar!", "rar"}, {0, 6, "\xFD" "7zXZ\0", "xz"}, {0, 3, "BZh", "bz2"},
    {0, 4, "\x28\xB5\x2F\xFD", "zst"}, {0, 8, "COLIBPKG", "colibri"},
    {0, 4, "\0\1\0\0", "ttf"}, {0, 4, "true", "ttf"}, {0, 4, "ttcf", "ttf"}, {0, 4, "OTTO", "otf"},
    {0, 4, "wOFF", "woff"}, {0, 4, "wOF2", "woff2"},
    {0, 3, "ID3", "mp3"}, {0, 4, "fLaC", "flac"}, {0, 4, "OggS", "ogg"}, {0, 4, "MThd", "midi"},
    {0, 4, "\x7F" "ELF", "elf"}, {0, 4, "\xCF\xFA\xED\xFE", "macho"}, {0, 4, "\xCA\xFE\xBA\xBE", "class"},
    {0, 15, "SQLite format 3", "sqlite"},
};

static int magic_fits(int i, const unsigned char *d, size_t n) {
    if (n < (size_t)(magics[i].at + magics[i].n)) return 0;
    for (int k = 0; k < magics[i].n; k++)
        if (magics[i].bytes[k] != '?' && (unsigned char)magics[i].bytes[k] != d[magics[i].at + k]) return 0;
    return 1;
}

static const Type *type_by_id(const char *id) {
    for (int i = 0; i < TYPES; i++) if (!strcmp(types[i].t.id, id)) return &types[i];
    return 0;
}

static const Type *type_by_name(const char *name) {
    const char *base = c_path_name(name), *dot = strrchr(base, '.');
    for (int pass = 0; pass < 2; pass++)                    /* whole names ("CMakeLists.txt") before endings */
        for (int i = 0; i < TYPES; i++)
            for (const char *e = types[i].ends; *e;) {
                size_t l = strcspn(e, " ");
                if (!pass && *e == '=' && strlen(base) == l - 1 && !strncmp(base, e + 1, l - 1)) return &types[i];
                if (pass && *e != '=' && dot && strlen(dot + 1) == l && !strncasecmp(dot + 1, e, l)) return &types[i];
                e += l;
                while (*e == ' ') e++;
            }
    return 0;
}

int c_is_text(const void *data, size_t n) {
    const unsigned char *d = data;
    size_t odd = 0, high = 0, i;
    if (n >= 2 && ((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF))) return 1;   /* UTF-16 */
    for (i = 0; i < n; i++) {
        if (d[i] == 0) return 0;
        if ((d[i] < 32 && d[i] != '\n' && d[i] != '\r' && d[i] != '\t' && d[i] != '\f' && d[i] != 27) || d[i] == 127) odd++;
        else if (d[i] >= 0x80) {                            /* a whole UTF-8 letter, or (old text) a single byte: a bit odd */
            int more = d[i] >= 0xF0 ? 3 : d[i] >= 0xE0 ? 2 : d[i] >= 0xC2 ? 1 : 0, k = 0;
            while (k < more && i + k + 1 < n && (d[i + k + 1] & 0xC0) == 0x80) k++;
            if (more && (k == more || i + k + 1 >= n)) i += k;
            else if (d[i] >= 0xA0) high++;                  /* a letter of Latin 1 */
            else odd++;
        }
    }
    return odd * 20 <= n && high * 4 <= n;                  /* at most 5 % control characters, 25 % such letters */
}

/* text says by itself what it is: "#!/usr/bin/env python3", "<?xml" */
static const char *text_hint(const char *t, size_t n) {
    static const struct { const char *word, *id; } runs[] = {
        {"python", "python"}, {"bash", "shell"}, {"zsh", "shell"}, {"/sh", "shell"}, {"node", "javascript"},
        {"perl", "perl"}, {"ruby", "ruby"}, {"php", "php"}, {"lua", "lua"}};
    size_t i = 0;
    char line[160];
    if (n >= 3 && !memcmp(t, "\xEF\xBB\xBF", 3)) i = 3;
    while (i < n && isspace((unsigned char)t[i])) i++;
    n -= i;
    if (n > sizeof(line) - 1) n = sizeof(line) - 1;
    memcpy(line, t + i, n);
    line[n] = 0;
    if (line[0] == '#' && line[1] == '!') {
        line[strcspn(line, "\r\n")] = 0;
        for (size_t k = 0; k < sizeof(runs) / sizeof(runs[0]); k++) if (strstr(line, runs[k].word)) return runs[k].id;
        return "shell";
    }
    if (!strncasecmp(line, "<!doctype html", 14) || !strncasecmp(line, "<html", 5)) return "html";
    if (!strncasecmp(line, "<svg", 4) || (!strncmp(line, "<?xml", 5) && strstr(line, "<svg"))) return "svg";
    if (!strncmp(line, "<?xml", 5)) return "xml";
    if (!strncmp(line, "<?php", 5)) return "php";
    if (!strncmp(line, "diff --git", 10)) return "diff";
    return 0;
}

const CFileType *c_file_type_of(const char *name, const void *head, size_t n) {
    const Type *by_name = type_by_name(name);
    const unsigned char *d = head;
    if (!n) return by_name && !(by_name->how & (BYTES | ZIP)) ? &by_name->t : &empty_file;
    for (int i = 0; i < (int)(sizeof(magics) / sizeof(magics[0])); i++) {
        const Type *t;
        if (!magic_fits(i, d, n)) continue;
        t = type_by_id(magics[i].id);
        if (!t) continue;
        if (!strcmp(t->t.id, "bmp") && n >= 18 && d[14] != 12 && d[14] != 40 && d[14] != 108 && d[14] != 124 && d[14] != 56 && d[14] != 52) continue;   /* a text that starts with "BM" */
        if (!strcmp(t->t.id, "ttf") && d[0] == 't' && c_is_text(d, n)) continue;                 /* "true ..." */
        if (!strcmp(t->t.id, "zip") && by_name && (by_name->how & ZIP)) return &by_name->t;
        if (by_name && by_name->t.group == t->t.group && by_name->how == BYTES && !strcmp(t->t.id, "mp4")) return &by_name->t;
        return &t->t;
    }
    if (n > 2 && d[0] == 'M' && d[1] == 'Z' && !c_is_text(d, n)) return &type_by_id("exe")->t;
    if (n > 2 && d[0] == 0xFF && (d[1] & 0xE0) == 0xE0 && by_name && !strcmp(by_name->t.id, "mp3")) return &by_name->t;   /* MP3 without a label */
    if (c_is_text(d, n)) {
        const char *hint = text_hint(head, n);
        if (hint && (!by_name || (by_name->how & (BYTES | ZIP)) || by_name->t.group == C_TYPE_TEXT || !strcmp(hint, "svg"))) return &type_by_id(hint)->t;
        if (by_name && !(by_name->how & (BYTES | ZIP))) return &by_name->t;
        return &unknown_text;
    }
    if (by_name && by_name->t.group == C_TYPE_MODEL && !(by_name->how & (BYTES | ZIP))) return &by_name->t;   /* a binary STL has no mark */
    return &unknown_data;
}

const CFileType *c_file_type(const char *path) {
    unsigned char head[4096];
    int fd = open(path, O_RDONLY);
    long n;
    if (fd < 0) return 0;
    n = (long)read(fd, head, sizeof(head));
    close(fd);
    if (n < 0) return 0;                                    /* a folder */
    return c_file_type_of(path, head, (size_t)n);
}

const CFileType *c_file_type_name(const char *name) {
    const Type *t = type_by_name(name);
    return t ? &t->t : &unknown_data;
}

int c_file_type_list(int i, const CFileType **t, const char **endings) {
    if (i < 0 || i >= TYPES) return 0;
    *t = &types[i].t;
    *endings = types[i].ends;
    return 1;
}

/* the groups: the name in files (views.txt, opens.txt), and for people */
static const struct { const char *id, *name; } groups[] = {
    {"data", "Other files"}, {"image", "Pictures"}, {"vector", "Drawings"}, {"pdf", "PDF documents"}, {"office", "Office documents"},
    {"colibri", "Colibri documents"}, {"model", "3D models"}, {"table", "Tables"}, {"archive", "Archives"}, {"font", "Fonts"}, {"sound", "Sound"},
    {"film", "Films"}, {"program", "Programs"}, {"markdown", "Markdown"}, {"text", "Text"}, {"code", "Program code"}};
#define GROUPS ((int)(sizeof(groups) / sizeof(groups[0])))
const char *c_type_group(int group) { return groups[group >= 0 && group < GROUPS ? group : 0].id; }
const char *c_type_group_name(int group) { return groups[group >= 0 && group < GROUPS ? group : 0].name; }
