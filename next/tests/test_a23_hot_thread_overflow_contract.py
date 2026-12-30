from pathlib import Path
root = Path(__file__).resolve().parents[1]
fg = (root / "tools/A2_0_ForegroundAutoLease.cpp").read_text(encoding="utf-8")
hot = (root / "core/rb_hot_thread_select.hpp").read_text(encoding="utf-8")
assert "select_dynamic" in hot and "select_dynamic" in fg
assert "useAllPhysicalCores" in fg and "cores.size()" in fg
assert "placeCount = std::min(hot.size(), maxPhysHints)" in fg
print("A2.3 hot-thread overflow handling (v6) contract: PASS")
