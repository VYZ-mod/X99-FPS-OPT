from pathlib import Path
root = Path(__file__).resolve().parents[1]
gui = (root / 'tools/X99FPSOPT.cpp').read_text(encoding='utf-8')
fg = (root / 'tools/A2_0_ForegroundAutoLease.cpp').read_text(encoding='utf-8')
proj = (root / 'project/X99FPSOPT_Combined.vcxproj').read_text(encoding='utf-8')

assert 'PairlatEntry' not in gui
assert 'pairlat.cpp' not in proj
assert 'winmm.lib' in proj
assert 'shadercpu_microarch.hpp' in proj

for needle in (
    'ForegroundApplyWithProfile', 'ForegroundRestoreOnce',
    'GetAsyncKeyState(VK_F1)', 'GetAsyncKeyState(VK_F2)',
    'kAllCoresCheckbox', 'kTimer1msCheckbox', 'kCpuzCheckbox',
    'g_activeIsCpuz', 'Beep(', 'showOsd(', 'X99FPSOPT_F1_log.txt'
):
    assert needle in gui, needle

for needle in (
    'preferred_core_order', 'findProcessPidByNames', 'cpuz_x64.exe', 'cpuz.exe',
    'timeBeginPeriod(1)', 'timeEndPeriod(1)', 'useAllPhysicalCores'
):
    assert needle in fg, needle
print('Unified GUI v6 (Microarch + boost ranking + 14C toggle + CPU-Z + 1ms timer) contract: PASS')
