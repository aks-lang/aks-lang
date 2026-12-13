<p align="center">
  <img src="images/icon.png" alt="AKS Logo" width="160" />
</p>

# AKS Compiler & Security for Visual Studio Code

Official Visual Studio Code extension for the **AKS Programming Language** — combining native LSP intelligence, integrated DAP debugging, compile-time secret-taint analysis (`@secret`), capability sandboxing (`@cap`), and formatting (`aksfmt`).

---

## Features

- **Full Syntax Highlighting & Snippets**: Covers AKS declarations, `@secret` / `@cap` / `@zkprove` / `@ephemeral` decorators, contracts (`requires`, `ensures`), algebraic effects, concurrency, regions, and `SecBin` / `SecPcap` / `SecTls` / `SecJwt` / `SecCrypto` / `SecNet` security APIs.
- **Native Language Server (LSP)**: Connects automatically to `aksls` (with `aks lsp` fallback) for real-time compiler diagnostics, type hints, and navigation.
- **Save-Time Security Diagnostics**: Runs `aks check --strict-secrets` on save (configurable via `aks.lintOnSave`) to catch secret-taint leaks (`AKS-SEC001`) directly in the Problems panel.
- **Integrated Debugging (DAP)**: Press `F5` with the **AKS Debugger** (`aks dap`) for breakpoints, stack traces, and variable inspection.
- **Formatter & Execution Commands**: Format with `aksfmt`, execute scripts (`AKS: Run Current File`), run unit tests (`AKS: Run Tests in Current File`), or run confined (`AKS: Run in Lockdown Sandbox`).
- **Automatic Toolchain Detection & Setup**: Finds `aks` / `aksls` / `aksfmt` in `PATH`, workspace `./build`, `~/.aks/bin`, or `%LOCALAPPDATA%\AKS\bin`, and offers one-click installation from GitHub Releases if missing.

---

## Getting Started

1. Install **AKS Compiler & Security** from the VS Code Marketplace (or Open VSX).
2. Open any `.aks` file.
3. If `aks` is not yet installed on `PATH`, click **`AKS: Install CLI`** in the bottom-left status bar (or run **AKS: Install / Locate AKS Toolchain** from the Command Palette).

---

## Debugging

Open an `.aks` file and start **Run and Debug** (`Ctrl+Shift+D` / `Cmd+Shift+D`), or add `.vscode/launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [
    {
      "type": "aks-dap",
      "request": "launch",
      "name": "Debug Current AKS File",
      "program": "${file}"
    }
  ]
}
```

---

## Extension Settings

| Setting | Default | Description |
| --- | --- | --- |
| `aks.executablePath` | `""` | Optional custom path to the `aks` binary |
| `aks.languageServerPath` | `""` | Optional custom path to `aksls` |
| `aks.autoInstallToolchain` | `true` | Offer to download/configure AKS if not found on `PATH` |
| `aks.lintOnSave` | `true` | Run `aks check --strict-secrets` on save |
| `aks.trace.server` | `"off"` | Trace LSP traffic (`off`, `messages`, `verbose`) |

---

## License

Licensed under the [MIT License](https://github.com/aks-lang/aks-lang/blob/main/LICENSE).
