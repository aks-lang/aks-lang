# AKS Security & RE Cookbook

Practical dependency-free workflows using the built-in AKS security toolchain (`aks` v1.2.7+).

## 1. Binary Triage, Sections, Imports & YARA-Style Wildcard Scans
```aks
let bin = SecBin.ReadBytes("sample.bin");
let info = SecBin.Inspect(bin);
print(info.format + " " + info.arch + " nx=" + info.nx + " pie=" + info.pie + " relro=" + info.relro);

let secs = SecBin.Sections(bin);
for (let s in secs) {
    print(s.name + " off=" + s.offset + " sz=" + s.size + " ent=" + s.entropy + " rwx=" + s.rwx);
}

let hits = SecBin.YaraScan(bin, "4D 5A ?? ?? 50 45 00 00");
let insns = SecAsm.Disasm(SecBin.Slice(bin, 0, 32), "x86_64", 4096);
let rop = SecAsm.FindGadgets(bin, "x86_64", "pop rdi");
```

## 2. Raw Wire HTTP & Authorized Network Enumeration
```aks
let targets = SecNet.CidrHosts("10.10.0.0/29");
let open_ports = SecNet.BannerScan(targets, [22, 80, 443], 500, "HEAD / HTTP/1.0\r\n\r\n");

let raw = "GET / HTTP/1.1\r\nHost: 10.10.0.2\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
let resp = SecHttp.SendRaw("10.10.0.2", 80, false, raw, 2000);
let tls_res = SecTls.AuditHost("10.10.0.2", 443, 3000);
```

Run strictly locked to authorized targets with a full JSONL audit log:
```bash
aks --lockdown --allow-net=10.10.0.0/29:22,80,443 --trace-caps=roe_audit.jsonl run audit.aks
```

## 3. Rules-of-Engagement (ROE) Signed Executables
Bake allowed CIDRs, folders, capability masks, and audit log destinations directly into an Ed25519-signed tool:
```bash
aks keygen --out roe_key
aks build audit.aks -o audit_tool \
  --sign-key roe_key.key \
  --cap-policy NET,FS_READ \
  --allow-net=10.10.0.0/24:80,443 \
  --allow-read=./loot \
  --trace-caps=roe_audit.jsonl
./audit_tool --verify-key roe_key.pub
```

## 4. Grammar & Constant-Assisted Fuzzing + SARIF Triage
```bash
aks fuzz tests/TestFuzzParser.aks --mode=http --timeout-ms=3000
aks fuzz tests/TestFuzzParser.aks --mode=json --max-runs=5000
aks check --strict-secrets --format=sarif -o security.sarif src/app.aks
```
