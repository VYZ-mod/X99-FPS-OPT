#include "../core/rb_x99_v4.hpp"
#include "../core/shadercpu_arch_style.hpp"
#include "../core/shadercpu_i18n.hpp"
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <iostream>
#include <string>

static bool containsBrand(const wchar_t* s) {
    if (!s) return false;
    std::wstring w(s);
    for (auto& ch : w) ch = static_cast<wchar_t>(std::towlower(ch));
    return (w.find(rbx99v4::decodeWidePrefix((const unsigned char[]){0x69,0x6e,0x74,0x65,0x6c}, 5)) != std::wstring::npos) || (w.find(rbx99v4::decodeWidePrefix((const unsigned char[]){0x78,0x65,0x6f,0x6e}, 4)) != std::wstring::npos);
}

static void checkAllStrings(const shadercpu::i18n::Strings& s, const char* name) {
    const wchar_t* fields[] = {
        s.lang_badge, s.app_title, s.app_subtitle, s.btn_train, s.btn_training,
        s.btn_save_bin, s.btn_activate, s.btn_restore, s.chk_beep_osd, s.chk_timer_1ms,
        s.chk_auto_mode, s.chk_all_cores, s.chk_target_cpuz, s.opt_10m, s.opt_15m,
        s.opt_30m, s.prog_ready_stage, s.prog_ready_meta, s.prog_init_stage,
        s.prog_init_detail, s.prog_done_stage, s.prog_done_detail, s.prog_cancel_stage,
        s.prog_cancel_detail, s.prog_fail_stage, s.prog_fail_detail, s.status_initial,
        s.status_restored, s.status_cpu_incompatible, s.status_wait_training,
        s.status_focus_game, s.status_apply_blocked, s.status_bin_already_ok,
        s.status_bin_none, s.status_bin_saved, s.status_train_busy, s.status_train_started,
        s.status_train_done, s.status_train_cancelled, s.status_train_failed,
        s.status_focus_lost, s.status_auto_rollback, s.note_admin_ok, s.note_admin_tip,
        s.cpu_label_cpu, s.cpu_label_cores, s.cpu_label_threads, s.cpu_label_smt,
        s.cpu_smt_mixed, s.cpu_label_l3, s.cpu_label_base, s.cpu_label_cur,
        s.cpu_label_max, s.cpu_unreported, s.cpu_unavailable, s.cpu_compat_ok,
        s.cpu_compat_no, s.topo_compat_ok, s.topo_compat_no, s.prof_not_trained,
        s.prof_ok, s.prof_stale, s.osd_restored, s.osd_blocked_cpu, s.osd_blocked_train,
        s.osd_blocked_focus, s.osd_blocked_prefix, s.osd_active_prefix, s.osd_rollback,
        s.osd_focus_lost, s.active_in, s.active_f2_hint, s.error_save_bin,
        s.log_restored, s.log_active, s.log_blocked
    };
    for (std::size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        assert(fields[i] != nullptr && fields[i][0] != L'\0');
        if (containsBrand(fields[i])) {
            std::cerr << "Brand leak in " << name << " field #" << i << "\n";
            assert(false);
        }
    }
}

int main() {
    // 1. Arch style checks
    static_assert(alignof(shadercpu::arch::CacheLinePadded<std::uint64_t>) == 64, "64B align required");
    static_assert(sizeof(shadercpu::arch::CacheLinePadded<std::uint64_t>) >= 64, "64B size required");
    assert(shadercpu::arch::wrapIndex(0, 3) == 0);
    assert(shadercpu::arch::wrapIndex(2, 3) == 2);
    assert(shadercpu::arch::wrapIndex(3, 3) == 0);
    assert(shadercpu::arch::wrapIndex(4, 3) == 1);

#if defined(__x86_64__) || defined(_M_X64)
    const unsigned int beforeCsr = _mm_getcsr();
    {
        shadercpu::arch::ScopedFlushDenormals g;
        const unsigned int insideCsr = _mm_getcsr();
        assert((insideCsr & 0x8040u) == 0x8040u);
    }
    const unsigned int afterCsr = _mm_getcsr();
    assert(afterCsr == beforeCsr);
#endif

    // 2. i18n automatic language detection mapping
    using shadercpu::i18n::UiLang;
    using shadercpu::i18n::langFromWinLangId;
    assert(langFromWinLangId(0x0416u) == UiLang::PtBR); // pt-BR
    assert(langFromWinLangId(0x0409u) == UiLang::EnUS); // en-US
    assert(langFromWinLangId(0x0C0Au) == UiLang::EsES); // es-ES
    assert(langFromWinLangId(0x040Au) == UiLang::EsES); // es-ES traditional
    assert(langFromWinLangId(0x0804u) == UiLang::ZhCN); // zh-CN simplified
    assert(langFromWinLangId(0x0411u) == UiLang::EnUS); // ja-JP -> fallback en-US
    assert(langFromWinLangId(0x0407u) == UiLang::EnUS); // de-DE -> fallback en-US

    // 3. String completeness & zero trademark leaks across all 4 languages
    checkAllStrings(shadercpu::i18n::getStrings(UiLang::EnUS), "EnUS");
    checkAllStrings(shadercpu::i18n::getStrings(UiLang::PtBR), "PtBR");
    checkAllStrings(shadercpu::i18n::getStrings(UiLang::EsES), "EsES");
    checkAllStrings(shadercpu::i18n::getStrings(UiLang::ZhCN), "ZhCN");

    std::cout << "ALL OFFICIAL ARCH-STYLE & 4-LANG I18N TESTS PASSED!\n";
    return 0;
}
