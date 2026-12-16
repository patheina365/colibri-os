// Runs extension.js in a pretend VS Code (started by test.py with the Mac's own JavaScript, jsc).
// arguments: the unpacked extension, a .c file of a Colibri program
"use strict";
const [folder, source] = arguments;
const info = JSON.parse(readFile(folder + "/package.json"));
const commands = {}, calls = [], listeners = {}, questions = [];
let failed = false, hoverProvider;
const check = (ok, what) => { print(`  ${ok ? "ok    " : "FAILED"}  ${what}`); if (!ok) failed = true; };
const settled = async () => { for (let i = 0; i < 50; i++) await null; };

const program = source.replace(/\/[^/]*$/, "");
let place = { sdk: folder + "/built-in/sdk", apps: null, program, system: null, suggestions: "none" };
const settings = {};
const doc = { languageId: "c", uri: { scheme: "file", fsPath: source }, getText: (range) => range ? range.word : readFile(source) };
const vscode = {
    workspace: {
        workspaceFolders: undefined, saveAll: async () => calls.push("save"), getWorkspaceFolder: () => undefined,
        getConfiguration: () => ({ get: (k) => settings[k] || "", update: async (k, v) => { settings[k] = v; } }),
    },
    window: {
        activeTextEditor: { document: doc },
        showInputBox: async () => "My Game",
        showOpenDialog: async () => [{ fsPath: "/chosen" }],
        showTextDocument: async (uri) => calls.push("show " + uri.fsPath),
        showInformationMessage: async (text, button) => { questions.push(text); return button; },
        showErrorMessage: (text) => calls.push("error " + text),
        onDidChangeActiveTextEditor: (f) => { listeners.editor = f; },
    },
    commands: { registerCommand: (name, f) => { commands[name] = f; }, executeCommand: (...a) => calls.push(a.slice(0, 2).map((x) => x.fsPath || x).join(" ")) },
    languages: { registerHoverProvider: (_, p) => { hoverProvider = p; } },
    extensions: { getExtension: () => undefined },
    tasks: { onDidEndTaskProcess: (f) => { listeners.end = f; }, executeTask: async (t) => calls.push("task " + t.execution.args.slice(1).join(" ")) },
    Uri: { file: (f) => ({ fsPath: f }) },
    Task: class { constructor(definition, scope, name, from, execution, matcher) { Object.assign(this, { definition, name, execution, matcher }); } },
    ProcessExecution: class { constructor(command, args) { Object.assign(this, { command, args }); } },
    Hover: class { constructor(text) { this.text = text.value; } },
    MarkdownString: class { appendText(t) { this.value = t; return this; } },
    TaskScope: { Workspace: 2 }, ConfigurationTarget: { Global: 1 },
};
const modules = {
    vscode, fs: { readFileSync: (f) => readFile(f) }, os: { homedir: () => "/home" },
    path: { join: (...p) => p.join("/"), dirname: (f) => f.replace(/\/[^/]*$/, ""), basename: (f) => f.replace(/.*\//, "") },
    child_process: { execFile: (_, args, done) => {
        calls.push("tool " + args.slice(1).join(" "));
        done(null, args[1] === "find" ? JSON.stringify(place) : args[1] === "new" ? "/chosen/mygame/mygame.c\n" : "", "");
    } },
};
const module = { exports: {} };
new Function("require", "module", "__dirname", readFile(folder + "/extension.js"))((name) => modules[name], module, folder);
const had = (call) => calls.includes(call);

(async () => {
    module.exports.activate({ subscriptions: [] });
    await settled();
    check(info.contributes.commands.every((c) => commands[c.command]) && Object.keys(commands).length === info.contributes.commands.length,
        "every command of package.json exists");
    check(had("setContext colibri.program") && had("tool suggestions " + program), "a Colibri program is noticed, suggestions are set up");
    check(questions.some((q) => q.includes("clangd")) && had("workbench.extensions.search @id:llvm-vs-code-extensions.vscode-clangd"), "says that clangd is missing");

    await commands["colibri.newProgram"]();
    check(had("tool new My Game /chosen") && had("show /chosen/mygame/mygame.c") && had("vscode.openFolder /chosen/mygame"), "New Program asks for a folder and opens the file");
    place.apps = "/repository/apps";
    await commands["colibri.newProgram"]();
    check(had("tool new My Game /repository/apps"), "New Program in the repository goes to apps/");

    await commands["colibri.build"]();
    check(had("save") && had("task build " + program), "Build saves and starts the task");
    listeners.end({ exitCode: 1, execution: { task: { definition: { type: "colibri" } } } });
    check(had("workbench.actions.view.problems"), "mistakes open the Problems list");
    place.apps = null;
    await commands["colibri.run"]();
    check(settings.systemFolder === "/chosen" && had("task run " + program + " --system /chosen"), "Run asks for Colibri OS once and starts the task");

    const note = async (word) => ((await hoverProvider.provideHover({ ...doc, getWordRangeAtPosition: () => ({ word }) }, 0)) || {}).text;
    check((await note("c_notify") || "").startsWith("a notification"), "hover: the comment behind c_notify");
    check((await note("EV_CLOSE") || "").length > 3 && (await note("C_FONT_BOLD") || "").startsWith("Inter"), "hover: the comments behind EV_CLOSE and C_FONT_BOLD");
    check(await note("c_button") === undefined, "hover: nothing for c_button (its comment stands above, clangd shows it)");
    check(!calls.some((c) => String(c).startsWith("error")), "no error message");
    print(failed ? "FAILED" : "all checked");
})().catch((e) => print("FAILED  " + e + "\n" + e.stack));
