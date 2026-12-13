import * as vscode from 'vscode';
import * as cp from 'child_process';
import * as net from 'net';
import { findToolExecutable } from './toolchain';

export class AksDebugAdapterDescriptorFactory implements vscode.DebugAdapterDescriptorFactory {
    private dapProcess?: cp.ChildProcess;

    constructor(private readonly context: vscode.ExtensionContext) {}

    async createDebugAdapterDescriptor(session: vscode.DebugSession): Promise<vscode.DebugAdapterDescriptor> {
        const aksPath = findToolExecutable('aks', this.context, 'executablePath');
        if (!aksPath) {
            throw new Error(
                "AKS compiler ('aks') not found. Run 'AKS: Install / Locate AKS Toolchain' or set 'aks.executablePath'."
            );
        }

        const program = session.configuration.program;
        if (!program) {
            throw new Error("No AKS program specified for debugging ('program' configuration property missing).");
        }

        const port = await this.getFreePort(4711);
        const args = ['dap', program, String(port)];

        this.dapProcess = cp.spawn(aksPath, args, {
            cwd: vscode.workspace.workspaceFolders?.[0]?.uri.fsPath || undefined,
            shell: false
        });

        this.dapProcess.stderr?.on('data', (data) => {
            console.error(`[AKS DAP] ${data}`);
        });

        await this.waitForPort(port, 4000);
        return new vscode.DebugAdapterServer(port);
    }

    dispose() {
        if (this.dapProcess && !this.dapProcess.killed) {
            this.dapProcess.kill();
        }
    }

    private waitForPort(port: number, timeoutMs: number): Promise<void> {
        const started = Date.now();
        return new Promise((resolve) => {
            const probe = () => {
                const socket = net.createConnection({ port, host: '127.0.0.1' });
                socket.once('connect', () => {
                    socket.end();
                    resolve();
                });
                socket.once('error', () => {
                    socket.destroy();
                    if (Date.now() - started >= timeoutMs || this.dapProcess?.exitCode !== null) {
                        resolve();
                    } else {
                        setTimeout(probe, 100);
                    }
                });
            };
            setTimeout(probe, 150);
        });
    }

    private getFreePort(defaultPort: number): Promise<number> {
        return new Promise((resolve) => {
            const srv = net.createServer();
            srv.listen(defaultPort, '127.0.0.1', () => {
                const address = srv.address() as net.AddressInfo;
                const port = address.port;
                srv.close(() => resolve(port));
            });
            srv.on('error', () => {
                const altSrv = net.createServer();
                altSrv.listen(0, '127.0.0.1', () => {
                    const address = altSrv.address() as net.AddressInfo;
                    const port = address.port;
                    altSrv.close(() => resolve(port));
                });
            });
        });
    }
}
