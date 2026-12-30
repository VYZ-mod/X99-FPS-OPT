from pathlib import Path
ROOT = Path(__file__).resolve().parents[1]
s = (ROOT / "tools/A2_1_BackgroundMemoryLease.cpp").read_text(encoding="utf-8")
assert "struct Candidate" in s and "processCreated" in s
assert "GetProcessTimes" in s and "GetProcessIdOfThread" in s
assert "processPath(verifyProcess)==candidate.second.fullPath" in s
assert "c->second.processCreated==it->processCreated" in s
assert "GetFullPathNameW" in s and "g_allowPaths.insert" in s
assert "g_allowNames.insert" in s and "allowedImage(path)" in s
assert "if(!sameProcess)" in s
assert "g_allowNames.empty() && g_allowPaths.empty()" in s
print("A2.1-HF2 process identity/path allowlist contract: PASS")
