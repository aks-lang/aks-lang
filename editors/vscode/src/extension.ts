import * as vscode from 'vscode';
import * as cp from 'child_process';
import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import {
    LanguageClient,
    LanguageClientOptions,
    ServerOptions
} from 'vscode-languageclient/node';
import { AksDebugAdapterDescriptorFactory } from './debugger';
import {
    installAksToolchain,
    quoteForShell,
    ResolvedToolchain,
    resolveToolchain
} from './toolchain';

let client: LanguageClient | undefined;
let outputChannel: vscode.OutputChannel;
let diagnosticCollection: vscode.DiagnosticCollection;
let statusBarItem: vscode.StatusBarItem;
let debugAdapterFactory: AksDebugAdapterDescriptorFactory | undefined;
let currentToolchain: ResolvedToolchain = {};

export async function activate(context: vscode.ExtensionContext) {
    outputChannel = vscode.window.createOutputChannel('AKS Language Support');
    diagnosticCollection = vscode.languages.createDiagnosticCollection('aks-security');
    statusBarItem = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 100);
    statusBarItem.command = 'aks.installToolchain';
    context.subscriptions.push(outputChannel, diagnosticCollection, statusBarItem);

    await refreshToolchainAndStartClient(context, true);

    debugAdapterFactory = new AksDebugAdapterDescriptorFactory(context);
    context.subscriptions.push(
        vscode.debug.registerDebugAdapterDescriptorFactory('aks-dap', debugAdapterFactory)
    );

    context.subscriptions.push(
        vscode.languages.registerDocumentFormattingEditProvider('aks', {
            provideDocumentFormattingEdits(document) {
                return provideFormattedEdits(document);
            }
        })
    );

    context.subscriptions.push(
        vscode.workspace.onDidSaveTextDocument((document) => {
            if (document.languageId !== 'aks') {
                return;
            }
            const lintOnSave = vscode.workspace.getConfiguration('aks').get<boolean>('lintOnSave', true);
            if (lintOnSave && currentToolchain.aksPath) {
                runSecurityDiagnostics(document);
            }
        }),
        vscode.workspace.onDidCloseTextDocument((document) => {
            diagnosticCollection.delete(document.uri);
        }),
        vscode.workspace.onDidChangeConfiguration(async (ev) => {
            if (ev.affectsConfiguration('aks.executablePath') || ev.affectsConfiguration('aks.languageServerPath')) {
                await restartLanguageClient(context);
            }
        })
    );

    context.subscriptions.push(
        vscode.commands.registerCommand('aks.runFile', () => runAksCommand(context, ['run'], 'AKS Runner')),
        vscode.commands.registerCommand('aks.runTests', () => runAksCommand(context, ['test'], 'AKS Tests')),
        vscode.commands.registerCommand('aks.runLockdown', () =>
            runAksCommand(context, ['--lockdown', 'run'], 'AKS Lockdown Sandbox')
        ),
        vscode.commands.registerCommand('aks.checkStrictSecrets', () => checkCurrentFileSecrets(context)),
        vscode.commands.registerCommand('aks.formatDocument', async () => {
            const editor = vscode.window.activeTextEditor;
            if (editor && editor.document.languageId === 'aks') {
                await vscode.commands.executeCommand('editor.action.formatDocument');
            }
        }),
        vscode.commands.registerCommand('aks.restartServer', async () => {
            await restartLanguageClient(context);
            vscode.window.showInformationMessage('AKS Language Server restarted.');
        }),
        vscode.commands.registerCommand('aks.installToolchain', async () => {
            const installed = await installAksToolchain(context, outputChannel);
            if (installed) {
                await restartLanguageClient(context);
            }
        })
    );
}

async function refreshToolchainAndStartClient(
    context: vscode.ExtensionContext,
    promptIfMissing: boolean
) {
    currentToolchain = await resolveToolchain(context);
    updateStatusBar();

    if (!currentToolchain.akslsPath && !currentToolchain.aksPath) {
        outputChannel.appendLine('AKS toolchain (aks / aksls) not detected on PATH or standard install locations.');
        const autoInstall = vscode.workspace.getConfiguration('aks').get<boolean>('autoInstallToolchain', true);
        const alreadyPrompted = context.globalState.get<boolean>('aks.promptedInstall', false);
        if (promptIfMissing && autoInstall && !alreadyPrompted) {
            await context.globalState.update('aks.promptedInstall', true);
            const action = await vscode.window.showInformationMessage(
                'AKS syntax highlighting is active, but the AKS compiler/LSP binary was not found on PATH.',
                'Install / Locate AKS',
                'Dismiss'
            );
            if (action === 'Install / Locate AKS') {
                const ok = await installAksToolchain(context, outputChannel);
                if (ok) {
                    currentToolchain = await resolveToolchain(context);
                    updateStatusBar();
                }
            }
        }
        return;
    }

    startLanguageClient();
}

function updateStatusBar() {
    if (currentToolchain.aksPath) {
        const ver = currentToolchain.version || 'ready';
        statusBarItem.text = `$(shield) AKS ${ver}`;
        statusBarItem.tooltip = `AKS CLI: ${currentToolchain.aksPath}\nLSP: ${
            currentToolchain.akslsPath || `${currentToolchain.aksPath} lsp`
        }`;
    } else {
        statusBarItem.text = '$(warning) AKS: Install CLI';
        statusBarItem.tooltip = 'Click to install or locate the AKS compiler and Language Server';
    }
    statusBarItem.show();
}

async function restartLanguageClient(context: vscode.ExtensionContext) {
    if (client) {
        try {
            await client.stop();
        } catch {
            // Ignore shutdown errors from stale processes
        }
        client = undefined;
    }
    await refreshToolchainAndStartClient(context, false);
}

function startLanguageClient() {
    const command = currentToolchain.akslsPath || currentToolchain.aksPath;
    if (!command) {
        return;
    }
    const args = currentToolchain.akslsPath ? [] : ['lsp'];

    const serverOptions: ServerOptions = {
        run: { command, args },
        debug: { command, args }
    };

    const clientOptions: LanguageClientOptions = {
        documentSelector: [{ scheme: 'file', language: 'aks' }],
        outputChannel,
        synchronize: {
            fileEvents: vscode.workspace.createFileSystemWatcher('**/*.aks')
        }
    };

    try {
        client = new LanguageClient(
            'aksLanguageServer',
            'AKS Language Server',
            serverOptions,
            clientOptions
        );
        client.start().catch((err) => {
            outputChannel.appendLine(`Language server failed to start (${command}): ${err}`);
        });
    } catch (err) {
        outputChannel.appendLine(`Error initializing LanguageClient: ${err}`);
    }
}

async function ensureAksPath(context: vscode.ExtensionContext): Promise<string | undefined> {
    if (!currentToolchain.aksPath) {
        currentToolchain = await resolveToolchain(context);
        updateStatusBar();
    }
    if (currentToolchain.aksPath) {
        return currentToolchain.aksPath;
    }
    const choice = await vscode.window.showErrorMessage(
        "AKS compiler ('aks') not found.",
        'Install / Locate AKS'
    );
    if (choice === 'Install / Locate AKS') {
        if (await installAksToolchain(context, outputChannel)) {
            currentToolchain = await resolveToolchain(context);
            updateStatusBar();
            return currentToolchain.aksPath;
        }
    }
    return undefined;
}

async function runAksCommand(
    context: vscode.ExtensionContext,
    subArgs: string[],
    terminalName: string
) {
    const editor = vscode.window.activeTextEditor;
    if (!editor || editor.document.languageId !== 'aks') {
        vscode.window.showWarningMessage('Open an AKS (.aks) file to run this command.');
        return;
    }

    if (editor.document.isDirty) {
        await editor.document.save();
    }

    const aksPath = await ensureAksPath(context);
    if (!aksPath) {
        return;
    }

    let terminal = vscode.window.terminals.find((t) => t.name === terminalName);
    if (!terminal) {
        terminal = vscode.window.createTerminal(terminalName);
    }

    const cmd = [quoteForShell(aksPath), ...subArgs, quoteForShell(editor.document.fileName)].join(' ');
    terminal.show();
    terminal.sendText(cmd);
}

async function checkCurrentFileSecrets(context: vscode.ExtensionContext) {
    const editor = vscode.window.activeTextEditor;
    if (!editor || editor.document.languageId !== 'aks') {
        vscode.window.showWarningMessage('Open an AKS (.aks) file to run security checks.');
        return;
    }
    if (editor.document.isDirty) {
        await editor.document.save();
    }
    const aksPath = await ensureAksPath(context);
    if (!aksPath) {
        return;
    }
    const count = await runSecurityDiagnostics(editor.document);
    if (count === 0) {
        vscode.window.showInformationMessage('AKS security check passed: 0 errors or secret leaks.');
    } else {
        vscode.window.showWarningMessage(`AKS security check reported ${count} diagnostic(s) in Problems.`);
    }
}

function runSecurityDiagnostics(document: vscode.TextDocument): Promise<number> {
    const aksPath = currentToolchain.aksPath;
    if (!aksPath) {
        return Promise.resolve(0);
    }

    return new Promise((resolve) => {
        cp.execFile(
            aksPath,
            ['check', '--strict-secrets', document.fileName],
            { timeout: 10000 },
            (err, stdout, stderr) => {
                const combined = `${stdout || ''}\n${stderr || ''}`;
                const diagnostics: vscode.Diagnostic[] = [];
                const linePattern = /\bline\s+(\d+)\s*:\s*(.+)$/i;

                for (const rawLine of combined.split(/\r?\n/)) {
                    const trimmed = rawLine.trim();
                    if (!trimmed) {
                        continue;
                    }
                    const match = trimmed.match(linePattern);
                    if (match) {
                        const lineNum = Math.max(0, Number.parseInt(match[1], 10) - 1);
                        const rangeLine = Math.min(lineNum, Math.max(0, document.lineCount - 1));
                        const range = document.lineAt(rangeLine).range;
                        const diag = new vscode.Diagnostic(
                            range,
                            match[2].trim(),
                            trimmed.startsWith('Warning')
                                ? vscode.DiagnosticSeverity.Warning
                                : vscode.DiagnosticSeverity.Error
                        );
                        diag.source = 'aks';
                        if (trimmed.includes('SEC001')) {
                            diag.code = 'AKS-SEC001';
                        }
                        diagnostics.push(diag);
                    }
                }

                if (err && diagnostics.length === 0) {
                    const summary = combined.trim().split(/\r?\n/)[0] || err.message;
                    if (summary && document.lineCount > 0) {
                        const diag = new vscode.Diagnostic(
                            document.lineAt(0).range,
                            summary,
                            vscode.DiagnosticSeverity.Error
                        );
                        diag.source = 'aks';
                        diagnostics.push(diag);
                    }
                }

                diagnosticCollection.set(document.uri, diagnostics);
                resolve(diagnostics.length);
            }
        );
    });
}

function provideFormattedEdits(document: vscode.TextDocument): Promise<vscode.TextEdit[]> {
    const formatter = currentToolchain.aksfmtPath;
    if (!formatter) {
        return Promise.resolve([]);
    }

    return new Promise((resolve) => {
        const tmpFile = path.join(os.tmpdir(), `aksfmt_${process.pid}_${Date.now()}.aks`);
        try {
            fs.writeFileSync(tmpFile, document.getText(), 'utf8');
        } catch {
            resolve([]);
            return;
        }

        cp.execFile(formatter, [tmpFile], { timeout: 8000 }, (err, stdout) => {
            fs.unlink(tmpFile, () => {});
            if (err || !stdout || stdout === document.getText()) {
                resolve([]);
                return;
            }
            const lastLine = Math.max(0, document.lineCount - 1);
            const fullRange = new vscode.Range(
                new vscode.Position(0, 0),
                document.lineAt(lastLine).range.end
            );
            resolve([vscode.TextEdit.replace(fullRange, stdout)]);
        });
    });
}

export function deactivate(): Thenable<void> | undefined {
    if (debugAdapterFactory) {
        debugAdapterFactory.dispose();
    }
    if (!client) {
        return undefined;
    }
    return client.stop();
}
