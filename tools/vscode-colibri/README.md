# Colibri OS for VS Code

Write programs for Colibri OS in Visual Studio Code. The Colibri SDK is already inside this extension.

## Install

1. In VS Code: **Extensions** (the squares on the left) → **...** at the top → **Install from VSIX...** → choose `colibri-1.0.0.vsix`.
2. For suggestions while typing, also install the free extension **clangd** (by LLVM). The Colibri extension offers it by itself.
3. Once, in the Terminal of the Mac:

   ```bash
   xcode-select --install
   ```
   ```bash
   brew install lld qemu
   ```

Building and the test PC work on a Mac with Apple chip and Homebrew (as `build.py` and `tools/run.py` do).

## Use

Press `Cmd+Shift+P` and type "Colibri":

| Command | What it does |
|---|---|
| **Colibri: New Program** | asks for a name and makes a small finished program to build on |
| **Colibri: Build** | compiles it; mistakes are in the **Problems** list, a click jumps to the line |
| **Colibri: Run in the test PC** | builds it and starts Colibri in a window (QEMU); your program opens by itself |

Build and Run are also buttons at the top right while a Colibri program is open.
The finished program is in the folder `output` next to your `.c` file.

### Building blocks

Type `colibri` in a `.c` file and choose one. Each says where it belongs.

| Type | You get |
|---|---|
| `colibri-program` | a whole program: a window with its event loop |
| `colibri-button`, `colibri-textfield` | a button, a text field |
| `colibri-menu` | the menu at the top of the screen |
| `colibri-open`, `colibri-save` | the system windows for opening and saving (they also answer to the menu) |
| `colibri-notify` | a notification |
| `colibri-office` | a whole program with the office look: tabs, ribbon, status bar |

### Help for the functions

Type `c_` for the list of all functions. Hold the mouse over a name to read what it does.
All of them are explained in `sdk/GUIDE.md`.

### The test PC needs Colibri itself

Inside the ColibriOS folder, run `python3 build.py` once. Without that folder: download the Colibri OS
zip, unpack it, and choose the unpacked folder when the extension asks.

## Change the extension

| File | What it is |
|---|---|
| `extension.js` | commands, buttons, questions, help under the mouse |
| `colibri_tool.py` | does the work: new program, build, run (also works in a terminal) |
| `snippets.json` | the building blocks |
| `make_vsix.py` | packs `output/colibri-<version>.vsix`, with the SDK as it is right now |
| `test.py` | builds every building block, makes and builds a new program ... (`--qemu`: also runs it) |

After a change to the SDK: `python3 test.py`, raise `version` in `package.json`, `python3 make_vsix.py`.
