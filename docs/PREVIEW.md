# Preview: one window for almost every file

Preview shows a file without opening the program it belongs to: pictures, PDF,
3D models, code in colours, text, tables, archives, fonts, and the bytes of
everything else. This page says how it is built and where a new kind of file
goes.

## The idea

```
 Files, Desktop, Text Editor ...          Preview            Files (space key)
              |                              |                      |
              +------------- SDK: c_view ----+---- c_quick_look ----+
                                |  a view of a file inside any window
                   pipes + shared memory (nothing else)
                                |
        +-----------+-----------+-----------+-----------+
     images       pdf        models       text        bytes      ... /system/viewers/<name>
        a program of its own for each group of files, started "confined"
```

* **A viewer** is a small program for one group of files. It draws into a
  picture that its host shows. It has no window.
* **`c_view`** (SDK) shows a file in a rectangle of *any* program's window: it
  finds out what the file is, starts the right viewer, passes on mouse, keys
  and size, and draws the finished picture. Preview is a toolbar around one
  `c_view`; the quick look of Files is another.
* **Nothing is made for Preview alone.** Every part is a call that all programs have.
* **Reading files is the system's file reader's work** (`/system/bin/open`, source `reader/`):
  pictures, PDF, models, Office files, archives, Markdown, tables, fonts, sound and films. A viewer
  asks it ("open this, give me page 3 as pixels") and draws the answer; so do Files, the Text
  Editor, CountBird, the Browser's pictures and the command `open --info FILE` in the Terminal and
  over SSH. Every reading function exists once in the system.

## Why viewers are programs of their own

A file from the internet may be broken on purpose. The code that reads it is the
code most likely to have a hole. So that code never runs in Preview itself:

* It runs in its own process. If it crashes, the host says so and offers another
  way to look at the file. Preview, Files and the system go on.
* It is started **confined** (`C_SPAWN_CONFINED`): it may read the files that lie
  right in the folder of its file (in folders inside it only with `C_SPAWN_FOLDERS`),
  the fonts and what lies next to its own program, use memory up to a limit, and talk
  through the pipes it was given. It may not write or delete, start programs, open
  windows, use the network, read settings, write into the system log or get sudo. A hole
  in the PDF reader therefore leads nowhere.
* Its host believes nothing: sizes are checked, texts are cut, and text for the clipboard is
  taken once, only after the person asked to copy.
* It ends when the program that started it ends.

## The file reader: /system/bin/open

```
 viewer (confined) / Files / CountBird / open --text ...      the file reader (confined, in the file's folder)
        |  c_read_open, c_read_ask ("info", "page 3 2.0 ...")         |  reader/open.c: one question after the other
        +----- question: a pipe -------------------------------->   |  reader/pdf*.c, picture.c, model.c, archive.c,
        <----- answer: shared memory, its size through a pipe --    |  doctext.c, svg.c, markdown.c, table.c, media.c,
                                                                       types.c, workbook.c, json.c, xml.c ...
```

* **One place.** The readers are not in the SDK any more, so no program has a copy of its own: a
  fix (or a new kind of file: one line in `reader/types.c`) reaches every program, also the apps
  installed long ago. The SDK only asks (`sdk/lib/read.c`) and draws what comes (`c_model_draw`,
  `c_markdown_draw`, `c_picture_draw`, the text area); it takes nothing it gets on trust: every
  number of a model, a Markdown layout, a table, a picture is checked again (`c_model_unpack` ...).
* **Started by whoever asks**, confined (`C_SPAWN_CONFINED`): it reads only the file's folder
  (`C_READ_FOLDERS`: and the folders below), writes nothing, starts nothing, has no network, at most
  1 GB of memory. A confined viewer may start it too: a confined program may start the system's
  commands in `/system/bin`, confined like itself, three at a time, and those may start nothing and make no
  shared memory of their own.
* **A broken file** can end the reader, never the one who asked: the answer is then "could not be
  read" and the next question starts a new reader. One that answers nothing for 60 seconds is
  ended. One that is asked nothing for 30 seconds ends by itself (64 programs at most can run);
  the next question starts it again, unnoticed.
* **The same questions are a command**: `open --info plan.pdf`, `open --text letter.docx`,
  `open --list photos.zip`, `open --table data.csv`, `open --type *`, `open --picture 800x600
  photo.jpg -o small.png`, `open --page 3 plan.pdf -o page3.png`, `open --ask "pagesizes; note"
  plan.pdf` (any question, `crash` too: the reader ends itself on purpose, to try what happens).
  `open FILE` alone opens it with its app, as a double click does.

## What the system got for this (for everybody)

| New | What | Why not something that was there |
|---|---|---|
| shared memory: `memfd_create`, `ftruncate`, `mmap(MAP_SHARED)`, the same calls as on Linux; SDK `c_shared` | two programs see the same memory | a pipe carries 16 KB at a time; one Retina picture is 16 MB |
| `C_SPAWN_CONFINED` in `CSpawn` | start a program that may only compute and read | there were only "all rights of the user" and "sudo" |
| the clipboard: `c_copy_text`, `c_paste_text` | copy in one program, paste in another | every program had a private one |

## Viewers

`viewers/<name>/` in the source becomes `/system/viewers/<name>/`:

```
viewers/pdf/
  pdf.c          the program; main() is one line: return c_viewer_main(&viewer, argc, argv);
  views.txt      what it shows: ids or groups of the SDK's file types, e.g. "pdf"
```

An installed app can bring one too: `viewer.app` and `views.txt` in its folder
in `/apps`. **A new viewer needs no change in Preview or the SDK**: the folder is
the registration. If several fit, the first that names the exact type wins over one
that names only its group, and one that names the group wins over `*` (the bytes viewer).

A viewer runs confined: it reads only its file and the files right next to it. With the word
`+folders` in its `views.txt` it may also read the folders below -- everything below the file: for
a model in `/documents`, all of `/documents` (the models viewer needs it: a glTF model keeps its
pictures in `textures/`). It still cannot write, send or start anything; what it reads it can only
draw. A viewer in an app (`viewer.app`) comes only with an install, which needs the sudo password.

A viewer fills in a `CViewer`: `open`, `draw`, `event`, `command` (zoom, page,
search ...), `info`. The SDK does the rest (the conversation below).

### The conversation

The host starts `viewer.app <file> <pixels>` with three files: commands in, answers
out, and the shared memory. That memory holds two pictures of `<pixels>` each: the
viewer draws into one while the host shows the other.

* host -> viewer: size, event, command, "picture n is shown now"
* viewer -> host: "picture n is ready, w x h", info (kind, pages, zoom, found ...), selected text, error

Every message has a fixed largest size, and the host believes nothing in it: sizes
are checked against the memory, texts are cut. A viewer that does not answer does not
stop the host (nothing waits).

## The building blocks

In the SDK (every program; they draw or ask, they do not read files from others):

| File | What | Used by |
|---|---|---|
| `file.c` | whole files into memory, text in other encodings | everybody |
| `read.c` | `c_read_...`: asking the file reader and taking its answers apart (`c_read_fields`, `c_read_list`, `c_read_table` ...); `c_image_load`, `c_image_decode` ask it too | viewers, Files, CountBird, the Browser, `open` |
| `filetype.c` | `c_file_type`: what is this file? The table comes from the reader once; endings are matched here | all viewers, Files, `c_open_path` |
| `opens.c` | `c_open_path`, `c_apps_for_file`, `c_default_app`, the card "Open with" | Files, desktop, Terminal, Preview, Settings |
| `code.c` | `c_code_line`: the colours of one line of code; languages are tables | text viewer, Text Editor |
| `textview.c`, `textedit.c` | `c_textview`: long text to read, mark, search and (with `C_TEXT_EDIT`) change; loads and saves files in their own encoding | Text Editor, Preview, text and bytes viewers |
| `view.c` | `c_view`, `c_quick_look`, `c_viewer_main` | Preview, Files, all viewers |
| `paint.c`, `raster.c` | shapes with smooth edges, curves, thick lines, clipping, see-through | the reader's PDF and SVG, the system's letters, symbols of the office apps |
| `outline.c`, `ttf.c`, `glyphs.c` | letters out of a font in memory: TrueType, CFF, Type 1 | the system's letters; the reader's PDF fonts and font samples |
| `model.c` | `c_model_draw` (depth, light, colours, pictures, smooth edges); `c_model_unpack` checks a model the reader sends | model viewer |
| `markdown.c` | `c_markdown_draw`, `c_markdown_find`: Markdown the reader laid out | markdown viewer |
| `table.c` | `c_read_table`: the cells of a table | table viewer, CountBird |
| `unpack.c` | `c_unpack`: the reader reads the archive, this writes (names made safe here) | Preview, `unzip` |
| `pack.c`, `picture.c`, `base64.c` | deflate and inflate (also for the Browser's web pages), PNG saving, `c_picture` (zoom), base64 | everybody |

In the file reader (`reader/`, only `/system/bin/open`):

| File | What it reads |
|---|---|
| `open.c` | the questions and the command |
| `types.c` | the table of all kinds of files and what their first bytes say |
| `picture.c` | PNG, JPEG, GIF, BMP, ICO, QOI |
| `pdf.c`, `pdfdraw.c`, `pdffont.c`, `fax.c`, `crypt.c` | PDF: pages, their letters and links |
| `model.c`, `json.c`, `xml.c` | STL, OBJ (+MTL and pictures), PLY, glTF / GLB, 3MF |
| `archive.c` | ZIP, TAR, .tar.gz, .gz: what is in them, one file out of them (checked) |
| `markdown.c` | Markdown laid out for a width |
| `table.c` | CSV and TSV (quotes, line ends in cells, the separator guessed) |
| `svg.c` | SVG drawings, drawn with `paint.c` |
| `doctext.c` | the text of Word, Excel, PowerPoint, OpenDocument, EPUB, RTF, PageBird, PowerBird, CountBird files |
| `workbook.c` | Excel workbooks to take over: cells, formulas, looks (CountBird) |
| `media.c` | length, sound, picture size, title of sound and film files |

## What happens on opening

* **Text and code can be edited** right in Preview and saved. The editor is not a viewer: it
  is the SDK's text area (`c_textview` with `C_TEXT_EDIT`), the same one the Text Editor is
  made of, and it runs in Preview itself, because a confined viewer may not write. What has a
  look of its own (Markdown, tables, drawings) opens in that look; "Edit" shows its text.
  Only clean text is opened for editing: turned into the editor's UTF-8 and back it must give
  exactly the same bytes. Anything else is shown for reading. Files that belong to the system
  open for reading; "Unlock" asks for the password.
* **3D models are for looking at**: turn, zoom, move.
* **Archives are unpacked** (ZIP, TAR, TAR.GZ): into a folder next to the file with its name
  ("Photos", or "Photos 2" when that exists), which Files then shows. Nothing is ever
  overwritten and the archive stays. The quick look does not unpack, it lists what is inside.
  Word, Excel and 3MF files are ZIPs too, but are opened as what they are.
* **Everything else** is shown by its viewer.

### Unpacking (`c_unpack`, for every program)

First into a folder with a temporary name; only when every file is there and every checksum
is right does it get its real name. On any error it is removed again. Refused: names with
`..`, a leading `/` or a backslash path, more files or more bytes than the limits and the free
space allow (what an archive claims and what really comes out are both counted),
archives with a password.

It is `c_unpack` (ZIP, TAR, .tar.gz / .tgz, a single .gz): the file reader reads the archive and
checks every checksum ("list", "part N"), the SDK writes. Opening an archive (a double click in
Files, `start` in the Terminal) starts Preview with it: a small window shows how far it is, then
Files shows the new folder ("Photos", or "Photos 2" if that is taken; where nothing may be written:
in Documents). The archive stays. What cannot be unpacked is said in Preview's strip, and Preview
shows what is in it. The quick look (space) and stepping through a folder in Preview only show the
contents (the archive viewer); there Preview has a button "Unpack". In the Terminal: `unzip [-l]`.
Links in an archive are not made (they could point anywhere): the note says how many were left
out. Letters a FAT stick cannot keep (`: * ? " < > |`) become `_`; the same name twice gets " 2".
Word, Excel and 3MF files are ZIPs inside, but they are not archives: they open as what they are.

## Opening files

One place decides which app opens a file: `sdk/lib/opens.c`. Double clicks in Files and on
the desktop, `start` in the Terminal, "Open with" and Settings all use it.

1. What the person chose for this ending, or for its group (Settings, Default Apps).
2. The app that names the ending in its `opens.txt`.
3. The app with `*` there: Preview. So installing an app for a kind of file takes over from
   Preview by itself.

An app can also say what it can open *when asked* (after `also:`): it is offered, but not
taken by itself. A choice for an app that is gone or no longer opens the ending is ignored.

**No app can make itself the default in secret.** The choice is kept in the settings of the
app Settings, for each person; the kernel lets an app write only its own settings, and an app
that has the name of another one but lies elsewhere has none. Others can only ask
(`c_default_app_ask`): Settings then shows a window, and the person decides.

## Testing

* `tests/host/fuzz.py <reader> <rounds> files...` (on the Mac): feeds the file reader damaged
  files with the compiler's memory checker on. The questions are asked as programs ask them; the
  reader answers in the test program itself (`read_here`), and what it sends is taken apart by the
  SDK as in a program -- also damaged, for the SDK must believe the reader nothing. Every new
  reader gets an entry there. `workbook` takes a bundle of a ZIP's parts ("@@@ name" before each)
  and packs them with the right checksums, so the damage reaches the XML inside.
  The reader `edit` types random keys into the text area and checks that undo and saving
  give the file back byte for byte.
* `tests/confined_test.c`: what a confined program may and may not do.
* `tests/host/crypt_test.c`: the ciphers of protected PDFs against known answers.
* `open --ask "crash; info" FILE` in Colibri: the reader ends on purpose, the next question works.
* `tests/host/show.py model file.stl 30 1 out.png`: draws a model on the Mac (turned by 30 degrees).

## Stages

1. File types, shared memory, confined programs, `c_view`, Preview, quick look;
   viewers for images, text and code, bytes.
2. PDF.
3. 3D models (with ZIP reading, JSON and XML in the SDK).
4. Markdown, tables, archives, fonts, SVG, Office files as text, Colibri's own formats.
5. The readers out of the SDK into one file reader of the system, `/system/bin/open`, that every
   program and the Terminal ask.

## PDF

What works: all pages with their own fonts (TrueType, CFF, Type 1, drawn letters, big Asian
fonts), pictures (JPEG, packed, fax), colour systems, colour runs, patterns, see-through
groups and soft masks, filled-in forms, layers, links inside the document, files with a broken
table, files that are protected but open without a password.

What does not (the strip at the bottom says so): files that need a password, pictures packed as
JPEG 2000 or JBIG2, Asian fonts that are not in the file, some rare blending. Colours are not
matched with colour profiles; ink colours (CMYK) are worked out simply. Filling in forms and
signatures are not possible.

To compare with another program, `tests/host/show.py pdf file.pdf 1 1.5 out.png` draws a page
on the Mac with the same code.

## 3D models

What works: STL (binary and text), OBJ with its colours (.mtl) and pictures, PLY (text and binary,
with colours), glTF 2.0 and GLB (several parts, moved and turned, colours, pictures; data inside or
in files next to it), 3MF (colours, parts made of parts, the "production" files in the ZIP).
Turn with the mouse, move with Shift (or the right button), zoom with the wheel, double click: all
of it again; the arrow keys turn it too. While it moves the picture is quick, when it stops smooth.
Faces without their own normals look round where they meet at a small angle (up to about 33
degrees), so boxes keep their edges. Models for 3D printers (STL, 3MF: +Z up) stand upright.

What does not: glTF packed with Draco or meshopt (the strip says so), pictures on 3MF models,
see-through parts (drawn solid), lines and single points, animations. At most 8 million points
and 10 million triangles. Models are only to look at; "Edit" is not offered for them.

## Markdown, tables, fonts

Markdown is shown laid out: headings, paragraphs with bold, `code` and links, lists (also inside
each other and numbered), quotes, code blocks, lines and tables. "Edit" in Preview shows it as text
to change. Slanted text is shown upright in another colour (Colibri has no slanted font); links and
pictures are shown, not followed or loaded. Tables (CSV, TSV) are a grid with the first row as the
heads, numbers on the right; the separator (`,` `;` tab) is guessed. Fonts (TrueType, OpenType)
show their own name, a sentence in five sizes and their letters, drawn from the file itself; web
fonts (WOFF) cannot be read yet.

## Drawings, documents, sound and films

SVG drawings: paths and shapes, colours, colour runs, see-through, thick and dashed lines, transforms,
`<use>`, CSS classes, text (with Colibri's fonts); not yet filters, masks, clipping paths, patterns,
markers and pictures inside. Word, Excel, PowerPoint, OpenDocument, EPUB, RTF and Colibri's own
PageBird, PowerBird and CountBird files show their text (tables with tabs), not how they look; to see
or change them: "Open with". Sound and films (WAV, MP3, FLAC, Ogg, MPEG-4, Matroska / WebM, AVI,
MIDI) show what they are -- length, title, artist, rate, picture size -- and say that Colibri cannot
play them yet.

## What it cannot do

No sound and no films (Colibri has no sound driver and no video decoder): those
files show what is in them, not more. No printing. Only text is edited; for the rest there is "Open with".
