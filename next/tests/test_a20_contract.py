from pathlib import Path
root = Path(__file__).resolve().parents[1]
fg = (root / "tools/A2_0_ForegroundAutoLease.cpp").read_text(encoding="utf-8")
assert "loadBinaryProfile" in fg
assert "hardwareMatches" in fg
assert "allow_ideal_processor_hints" in fg
assert "SetThreadIdealProcessorEx" in fg
assert "restoreLease" in fg
assert "loadPairlat" not in fg
print("A2.0 ShaderCPU profile-gated foreground lease (NO Pairlat) contract: PASS")
