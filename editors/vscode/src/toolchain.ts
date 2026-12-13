import * as vscode from 'vscode';
import * as path from 'path';
import * as fs from 'fs';
import * as os from 'os';
import * as cp from 'child_process';
import * as https from 'https';

const GITHUB_RELEASE_API = 'https://api.github.com/repos/aks-lang/aks-lang/releases/latest';
const GITHUB_RELEASES_PAGE = 'https://github.com/aks-lang/aks-lang/releases/latest';

export interface ResolvedToolchain {
    aksPath?: string;
    akslsPath?: string;
    aksfmtPath?: string;
    akslintPath?: string;
    version?: string;
}

function isExecutableFile(candidate: string): boolean {
    try {
        const stat = fs.statSync(candidate);
        if (!stat.isFile()) {
            return false;
        }
        if (process.platform !== 'win32') {
            fs.accessSync(candidate, fs.constants.X_OK);
        }
        return true;
    } catch {
        return false;
    }
}

function searchOnPath(toolName: string): string | undefined {
    const ext = process.platform === 'win32' ? '.exe' : '';
    const fileName = toolName.endsWith(ext) ? toolName : `${toolName}${ext}`;
    const envPath = process.env.PATH || '';
    for (const dir of envPath.split(path.delimiter)) {
        if (!dir) {
            continue;
        }
        const candidate = path.join(dir, fileName);
        if (isExecutableFile(candidate)) {
            return candidate;
        }
    }
    return undefined;
}

export function findToolExecutable(
    toolName: 'aks' | 'aksls' | 'aksfmt' | 'akslint',
    context: vscode.ExtensionContext,
    configKey?: string
): string | undefined {
    const config = vscode.workspace.getConfiguration('aks');
    const ext = process.platform === 'win32' ? '.exe' : '';
    const fileName = `${toolName}${ext}`;

    if (configKey) {
        const configured = (config.get<string>(configKey) || '').trim();
        if (configured && configured !== toolName) {
            if (isExecutableFile(configured)) {
                return configured;
            }
            const onPath = searchOnPath(configured);
            if (onPath) {
                return onPath;
            }
        }
    }

    const candidates: string[] = [];

    for (const folder of vscode.workspace.workspaceFolders || []) {
        const ws = folder.uri.fsPath;
        candidates.push(
            path.join(ws, 'build', fileName),
            path.join(ws, 'build-cmake', fileName),
            path.join(ws, fileName)
        );
    }

    candidates.push(path.join(context.globalStorageUri.fsPath, 'bin', fileName));

    const home = os.homedir();
    candidates.push(path.join(home, '.aks', 'bin', fileName));
    if (process.platform === 'win32') {
        const localAppData = process.env.LOCALAPPDATA || path.join(home, 'AppData', 'Local');
        const programFiles = process.env.ProgramFiles || 'C:\\Program Files';
        candidates.push(
            path.join(localAppData, 'AKS', 'bin', fileName),
            path.join(programFiles, 'AKS', 'bin', fileName)
        );
    } else {
        candidates.push(
            path.join('/usr/local/bin', fileName),
            path.join('/usr/bin', fileName)
        );
    }

    for (const candidate of candidates) {
        if (isExecutableFile(candidate)) {
            return candidate;
        }
    }

    return searchOnPath(toolName);
}

export function probeVersion(aksPath: string): Promise<string | undefined> {
    return new Promise((resolve) => {
        cp.execFile(aksPath, ['--version'], { timeout: 4000 }, (err, stdout, stderr) => {
            if (err) {
                resolve(undefined);
                return;
            }
            const text = `${stdout}\n${stderr}`.trim();
            const match = text.match(/v?(\d+\.\d+\.\d+)/);
            resolve(match ? `v${match[1]}` : text.split(/\r?\n/)[0] || undefined);
        });
    });
}

export async function resolveToolchain(context: vscode.ExtensionContext): Promise<ResolvedToolchain> {
    const aksPath = findToolExecutable('aks', context, 'executablePath');
    const akslsPath = findToolExecutable('aksls', context, 'languageServerPath');
    const aksfmtPath = findToolExecutable('aksfmt', context);
    const akslintPath = findToolExecutable('akslint', context);
    const version = aksPath ? await probeVersion(aksPath) : undefined;
    return { aksPath, akslsPath, aksfmtPath, akslintPath, version };
}

export function quoteForShell(value: string): string {
    if (process.platform === 'win32') {
        return `"${value.replace(/"/g, '\\"')}"`;
    }
    return `'${value.replace(/'/g, `'\\''`)}'`;
}

function fetchJson<T>(url: string, redirects = 5): Promise<T> {
    return new Promise((resolve, reject) => {
        const req = https.get(
            url,
            { headers: { 'User-Agent': 'aks-vscode-extension', 'Accept': 'application/vnd.github+json' } },
            (res) => {
                const status = res.statusCode || 0;
                if (status >= 300 && status < 400 && res.headers.location && redirects > 0) {
                    res.resume();
                    resolve(fetchJson<T>(res.headers.location, redirects - 1));
                    return;
                }
                if (status !== 200) {
                    res.resume();
                    reject(new Error(`HTTP ${status} while querying ${url}`));
                    return;
                }
                const chunks: Buffer[] = [];
                res.on('data', (d: Buffer) => chunks.push(d));
                res.on('end', () => {
                    try {
                        resolve(JSON.parse(Buffer.concat(chunks).toString('utf8')) as T);
                    } catch (err) {
                        reject(err);
                    }
                });
            }
        );
        req.on('error', reject);
        req.setTimeout(15000, () => {
            req.destroy(new Error('Request timed out'));
        });
    });
}

function downloadFile(url: string, destPath: string, redirects = 5): Promise<void> {
    return new Promise((resolve, reject) => {
        const req = https.get(
            url,
            { headers: { 'User-Agent': 'aks-vscode-extension' } },
            (res) => {
                const status = res.statusCode || 0;
                if (status >= 300 && status < 400 && res.headers.location && redirects > 0) {
                    res.resume();
                    resolve(downloadFile(res.headers.location, destPath, redirects - 1));
                    return;
                }
                if (status !== 200) {
                    res.resume();
                    reject(new Error(`HTTP ${status} while downloading ${url}`));
                    return;
                }
                fs.mkdirSync(path.dirname(destPath), { recursive: true });
                const file = fs.createWriteStream(destPath);
                res.pipe(file);
                file.on('finish', () => {
                    file.close(() => resolve());
                });
                file.on('error', (err) => {
                    fs.unlink(destPath, () => reject(err));
                });
            }
        );
        req.on('error', reject);
        req.setTimeout(60000, () => {
            req.destroy(new Error('Download timed out'));
        });
    });
}

interface GitHubReleaseAsset {
    name: string;
    browser_download_url: string;
}

interface GitHubRelease {
    tag_name: string;
    assets?: GitHubReleaseAsset[];
}

export async function installAksToolchain(
    context: vscode.ExtensionContext,
    outputChannel: vscode.OutputChannel
): Promise<boolean> {
    try {
        return await vscode.window.withProgress(
            {
                location: vscode.ProgressLocation.Notification,
                title: 'Installing AKS Toolchain',
                cancellable: false
            },
            async (progress) => {
                progress.report({ message: 'Checking latest release on GitHub...' });
                const release = await fetchJson<GitHubRelease>(GITHUB_RELEASE_API);
                const assets = release.assets || [];

                if (process.platform === 'linux' && process.arch === 'x64') {
                    const asset = assets.find((a) => a.name === 'aks-linux-x64');
                    if (asset) {
                        const binDir = path.join(context.globalStorageUri.fsPath, 'bin');
                        const dest = path.join(binDir, 'aks');
                        progress.report({ message: `Downloading ${asset.name} (${release.tag_name})...` });
                        await downloadFile(asset.browser_download_url, dest);
                        fs.chmodSync(dest, 0o755);
                        outputChannel.appendLine(`Installed ${asset.name} (${release.tag_name}) to ${dest}`);
                        vscode.window.showInformationMessage(`AKS ${release.tag_name} installed to ${dest}.`);
                        return true;
                    }
                } else if (process.platform === 'win32' && process.arch === 'x64') {
                    const installer = assets.find((a) => /^aks-installer-.*\.exe$/i.test(a.name));
                    if (installer) {
                        const tmpExe = path.join(os.tmpdir(), installer.name);
                        progress.report({ message: `Downloading ${installer.name}...` });
                        await downloadFile(installer.browser_download_url, tmpExe);
                        outputChannel.appendLine(`Downloaded Windows installer to ${tmpExe}`);
                        const launch = await vscode.window.showInformationMessage(
                            `Downloaded ${installer.name}. Run the AKS installer now?`,
                            'Run Installer',
                            'Open Folder'
                        );
                        if (launch === 'Run Installer') {
                            cp.spawn(tmpExe, [], { detached: true, stdio: 'ignore' }).unref();
                            return true;
                        }
                        if (launch === 'Open Folder') {
                            await vscode.commands.executeCommand('revealFileInOS', vscode.Uri.file(tmpExe));
                        }
                        return false;
                    }
                }

                const choice = await vscode.window.showInformationMessage(
                    `No direct binary installer found for ${process.platform}/${process.arch} in release ${release.tag_name}. Open releases page or locate an existing binary?`,
                    'Open GitHub Releases',
                    'Select Binary...'
                );
                if (choice === 'Open GitHub Releases') {
                    await vscode.env.openExternal(vscode.Uri.parse(GITHUB_RELEASES_PAGE));
                } else if (choice === 'Select Binary...') {
                    const picked = await vscode.window.showOpenDialog({
                        canSelectMany: false,
                        title: 'Select aks executable'
                    });
                    if (picked && picked[0]) {
                        await vscode.workspace
                            .getConfiguration('aks')
                            .update('executablePath', picked[0].fsPath, vscode.ConfigurationTarget.Global);
                        return true;
                    }
                }
                return false;
            }
        );
    } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        outputChannel.appendLine(`Toolchain installation failed: ${msg}`);
        vscode.window.showErrorMessage(
            `Could not download AKS toolchain (${msg}). You can build from source or configure 'aks.executablePath'.`
        );
        return false;
    }
}
