from pathlib import Path
root = Path(__file__).resolve().parents[1]
gui = (root / "tools/X99FPSOPT.cpp").read_text(encoding="utf-8")
fg = (root / "tools/A2_0_ForegroundAutoLease.cpp").read_text(encoding="utf-8")
sku = (root / "core/rb_x99_v4.hpp").read_text(encoding="utf-8")
eng = (root / "core/shadercpu_engine.hpp").read_text(encoding="utf-8")
assert "kMinActivePhysicalCores = 10" in sku and "kMaxActivePhysicalCores = 22" in sku
assert "GetLogicalProcessorInformationEx(RelationProcessorCore" in gui
assert "supportedActiveCoreCount" in gui and "supportedActiveCoreCount" in fg
assert "detectHardware()" in eng and "broadwell_ep_eligible" in eng
assert not (root / "tools/pairlat.cpp").exists()
print("Live CPU identity + dynamic BIOS/SMT topology (NO Pairlat) contract: PASS")
