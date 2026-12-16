// Colibri OS for VS Code: commands, buttons and questions.
// The work itself (new program, build, run) is done by colibri_tool.py.
"use strict";
const vscode = require("vscode");
const fs = require("fs");
const os = require("os");
const path = require("path");
const { execFile } = require("child_process");

const TOOL = path.join(__dirname, "colibri_tool.py");
const CLANGD = "llvm-vs-code-extensions.vscode-clangd";

// --- colibri_tool.py -----------------------------------------------------------
function toolArguments(args) {
    const settings = vscode.workspace.getConfiguration("colibri");
    const sdk = settings.get("sdkFolder"), system = settings.get("systemFolder");
    return [TOOL, ...args, ...(sdk ? ["--sdk", sdk] : []), ...(system ? ["--system", system] : [])];
}

function tool(...args) {
    return new Promise((done, failed) => {
        execFile("python3", toolArguments(args), (error, stdout, stderr) => {
            if (!error) done(stdout.trim());
            else if (error.code === "ENOENT") failed(new Error("Python 3 is missing. Install it with: xcode-select --install"));
            else failed(new Error(stderr.trim() || error.message));
        });
    });
}

// What belongs to a folder: { sdk, apps, program, system, suggestions } (see "find" in colibri_tool.py)
const find = async (folder) => JSON.parse(await tool("find", folder));

// --- New Program -----------------------------------------------------------------
async function newProgram() {
    const name = await vscode.window.showInputBox({
        title: "New Colibri program", prompt: "What is your program called?", placeHolder: "My Game",
    });
    if (!name) return;
    const open = vscode.workspace.workspaceFolders;
    const start = open ? open[0].uri.fsPath : os.homedir();
    let folder = (await find(start)).apps;          // inside the ColibriOS folder: apps/, where build.py looks
    if (!folder) {
        const chosen = await vscode.window.showOpenDialog({
            title: "Where should the program's folder go?", openLabel: "Create Here",
            canSelectFolders: true, canSelectFiles: false, defaultUri: vscode.Uri.file(start),
        });
        if (!chosen) return;
        folder = chosen[0].fsPath;
    }
    const file = vscode.Uri.file(await tool("new", name, folder));
    await vscode.window.showTextDocument(file);
    if (vscode.workspace.getWorkspaceFolder(file)) return;
    const answer = await vscode.window.showInformationMessage("Your program is ready. Show its folder on the left?", "Open Folder");
    if (answer) vscode.commands.executeCommand("vscode.openFolder", vscode.Uri.file(path.dirname(file.fsPath)));
}

// --- Build and Run ------------------------------------------------------------------
let lastProgram;                // so that Build works while e.g. the output is in front

async function currentProgram() {
    const editor = vscode.window.activeTextEditor;
    if (editor && editor.document.uri.scheme === "file") {
        const place = await find(path.dirname(editor.document.uri.fsPath));
        if (place.program) lastProgram = place.program;
    }
    if (!lastProgram) throw new Error("Open a .c file of your program first.");
    return lastProgram;
}

async function runTask(what, title, program) {
    await vscode.workspace.saveAll(false);
    const task = new vscode.Task({ type: "colibri", what, program }, vscode.TaskScope.Workspace,
        `${title}: ${path.basename(program)}`, "Colibri",
        new vscode.ProcessExecution("python3", toolArguments([what, program]), { cwd: program }), "$colibri");
    task.presentationOptions = { clear: true, showReuseMessage: false };
    await vscode.tasks.executeTask(task);
}

const build = async () => runTask("build", "Build", await currentProgram());

async function run() {
    const program = await currentProgram();
    const place = await find(program);
    if (!place.system && !place.apps) {             // only the SDK here: where is Colibri OS itself?
        const answer = await vscode.window.showInformationMessage(
            "The test PC needs Colibri OS itself. Download the Colibri OS zip, unpack it, and choose that folder (with EFI and COLIBRI in it).",
            "Choose Folder");
        const chosen = answer && await vscode.window.showOpenDialog({ canSelectFolders: true, canSelectFiles: false, openLabel: "Use This Colibri" });
        if (!chosen) return;
        await vscode.workspace.getConfiguration("colibri").update("systemFolder", chosen[0].fsPath, vscode.ConfigurationTarget.Global);
    }
    await runTask("run", "Test PC", program);
}

// --- Suggestions and help while typing ----------------------------------------------------
// clangd (another extension) does this; it only has to know where the SDK is (compile_flags.txt).
const looked = new Set();       // folders that were already asked about
let toldAboutClangd = false;

async function lookAt(editor) {
    const doc = editor && editor.document;
    const colibri = Boolean(doc) && doc.languageId === "c" && doc.uri.scheme === "file" && /#include\s*[<"]colibri\.h[>"]/.test(doc.getText());
    vscode.commands.executeCommand("setContext", "colibri.program", colibri);
    if (!colibri) return;
    const folder = path.dirname(doc.uri.fsPath);
    if (looked.has(folder)) return;
    looked.add(folder);
    const state = (await find(folder)).suggestions;
    if (state === "old") await tool("suggestions", folder);
    if (state === "none") {
        const answer = await vscode.window.showInformationMessage(
            "Turn on suggestions for the Colibri functions? This puts a small file, compile_flags.txt, next to your program.", "Turn On");
        if (answer) await tool("suggestions", folder);
    }
    if (!vscode.extensions.getExtension(CLANGD) && !toldAboutClangd) {
        toldAboutClangd = true;
        const answer = await vscode.window.showInformationMessage(
            'Suggestions while typing come from the free extension "clangd". It is not installed yet.', "Show It");
        if (answer) vscode.commands.executeCommand("workbench.extensions.search", "@id:" + CLANGD);
    }
}

// clangd shows the comments ABOVE a function. Many in colibri.h and abi.h stand BEHIND it:
//     int c_notify(const char *text);    /* a notification at the top right */
// So this reads those from the SDK and adds them when the mouse is over the name.
function commentsBehind(header) {
    const notes = new Map();
    const line = /^(?:#define[ \t]+(\w+)\b[^\n]*?|\w[^\n;]*?\b(c_\w+)\([^;]*\);)[ \t]*\/\*([\s\S]*?)\*\//gm;
    for (const [, macro, func, note] of header.matchAll(line)) notes.set(macro || func, note.replace(/\s+/g, " ").trim());
    return notes;
}

const notesOf = new Map();      // folder of a program -> its SDK's comments

async function hover(doc, position) {
    const range = doc.getWordRangeAtPosition(position, /\w+/);
    if (!range || doc.uri.scheme !== "file") return;
    const folder = path.dirname(doc.uri.fsPath);
    if (!notesOf.has(folder)) {
        const { sdk } = await find(folder);
        notesOf.set(folder, commentsBehind(["include/colibri.h", "abi.h"].map((f) => fs.readFileSync(path.join(sdk, f), "utf8")).join("\n")));
    }
    const note = notesOf.get(folder).get(doc.getText(range));
    return note && new vscode.Hover(new vscode.MarkdownString().appendText(note), range);
}

// --- Start ---------------------------------------------------------------------------------
function activate(context) {
    const safely = (work) => (...args) => work(...args).catch((e) => { vscode.window.showErrorMessage("Colibri: " + e.message); });
    context.subscriptions.push(
        vscode.commands.registerCommand("colibri.newProgram", safely(newProgram)),
        vscode.commands.registerCommand("colibri.build", safely(build)),
        vscode.commands.registerCommand("colibri.run", safely(run)),
        vscode.languages.registerHoverProvider({ language: "c", scheme: "file" }, { provideHover: hover }),
        vscode.window.onDidChangeActiveTextEditor(safely(lookAt)),
        vscode.tasks.onDidEndTaskProcess((e) => {       // 1 = mistakes in the program (see colibri_tool.py)
            if (e.execution.task.definition.type === "colibri" && e.exitCode === 1) vscode.commands.executeCommand("workbench.actions.view.problems");
        }));
    safely(lookAt)(vscode.window.activeTextEditor);
}

module.exports = { activate };
