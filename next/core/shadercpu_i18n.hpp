#ifndef SHADERCPU_I18N_HPP
#define SHADERCPU_I18N_HPP

// ShaderCPU Official — Centralized Internationalization (i18n) System
// Supports 4 UI languages with automatic Windows UI language detection:
//   - pt-BR (Portuguese - Brazil)
//   - en-US (English - default fallback for any unsupported OS language)
//   - es-ES (Spanish)
//   - zh-CN (Simplified Chinese)
// Zero commercial trademark references inside UI copy.
// Pure C++ header so language selection & completeness are testable on Linux/Windows.

#include <cstdint>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace shadercpu {
namespace i18n {

enum class UiLang : std::uint8_t {
    EnUS = 0,
    PtBR = 1,
    EsES = 2,
    ZhCN = 3
};

// Pure mapping from Win32 LANGID (primary language ID = langId & 0x3FF).
// Falls back cleanly to English for unsupported languages.
inline UiLang langFromWinLangId(unsigned short langId) noexcept {
    const unsigned short primary = static_cast<unsigned short>(langId & 0x3FFu);
    const unsigned short sub     = static_cast<unsigned short>((langId >> 10) & 0x3Fu);
    switch (primary) {
    case 0x16u: // LANG_PORTUGUESE
        return (sub == 0x01u || sub == 0x02u || sub == 0x00u) ? UiLang::PtBR : UiLang::PtBR;
    case 0x0Au: // LANG_SPANISH
        return UiLang::EsES;
    case 0x04u: // LANG_CHINESE
        // SUBLANG_CHINESE_SIMPLIFIED (0x02) or SINGAPORE (0x04) -> ZhCN; otherwise fallback EnUS
        if (sub == 0x02u || sub == 0x04u || sub == 0x00u) return UiLang::ZhCN;
        return UiLang::EnUS;
    case 0x09u: // LANG_ENGLISH
    default:
        return UiLang::EnUS;
    }
}

inline UiLang detectSystemLanguage() noexcept {
#if defined(_WIN32)
    return langFromWinLangId(static_cast<unsigned short>(GetUserDefaultUILanguage()));
#else
    return UiLang::EnUS;
#endif
}

inline const wchar_t* preferredFontFace(UiLang lang) noexcept {
    // Simplified Chinese uses Microsoft YaHei UI for crisp CJK glyphs.
    // Latin scripts use Bahnschrift (geometric DIN-style tech font on Win10/11).
    return (lang == UiLang::ZhCN) ? L"Microsoft YaHei UI" : L"Bahnschrift";
}

struct Strings {
    const wchar_t* lang_badge;
    const wchar_t* app_title;
    const wchar_t* app_subtitle;
    const wchar_t* btn_train;
    const wchar_t* btn_training;
    const wchar_t* btn_save_bin;
    const wchar_t* btn_activate;
    const wchar_t* btn_restore;
    const wchar_t* chk_beep_osd;
    const wchar_t* chk_timer_1ms;
    const wchar_t* chk_auto_mode;
    const wchar_t* chk_all_cores;
    const wchar_t* chk_target_cpuz;
    const wchar_t* opt_10m;
    const wchar_t* opt_15m;
    const wchar_t* opt_30m;
    const wchar_t* prog_ready_stage;
    const wchar_t* prog_ready_meta;
    const wchar_t* prog_init_stage;
    const wchar_t* prog_init_detail;
    const wchar_t* prog_done_stage;
    const wchar_t* prog_done_detail;
    const wchar_t* prog_cancel_stage;
    const wchar_t* prog_cancel_detail;
    const wchar_t* prog_fail_stage;
    const wchar_t* prog_fail_detail;
    const wchar_t* status_initial;
    const wchar_t* status_restored;
    const wchar_t* status_cpu_incompatible;
    const wchar_t* status_wait_training;
    const wchar_t* status_focus_game;
    const wchar_t* status_apply_blocked;
    const wchar_t* status_bin_already_ok;
    const wchar_t* status_bin_none;
    const wchar_t* status_bin_saved;
    const wchar_t* status_train_busy;
    const wchar_t* status_train_started;
    const wchar_t* status_train_done;
    const wchar_t* status_train_cancelled;
    const wchar_t* status_train_failed;
    const wchar_t* status_focus_lost;
    const wchar_t* status_auto_rollback;
    const wchar_t* note_admin_ok;
    const wchar_t* note_admin_tip;
    const wchar_t* cpu_label_cpu;
    const wchar_t* cpu_label_cores;
    const wchar_t* cpu_label_threads;
    const wchar_t* cpu_label_smt;
    const wchar_t* cpu_smt_mixed;
    const wchar_t* cpu_label_l3;
    const wchar_t* cpu_label_base;
    const wchar_t* cpu_label_cur;
    const wchar_t* cpu_label_max;
    const wchar_t* cpu_unreported;
    const wchar_t* cpu_unavailable;
    const wchar_t* cpu_compat_ok;
    const wchar_t* cpu_compat_no;
    const wchar_t* topo_compat_ok;
    const wchar_t* topo_compat_no;
    const wchar_t* prof_not_trained;
    const wchar_t* prof_ok;
    const wchar_t* prof_stale;
    const wchar_t* osd_restored;
    const wchar_t* osd_blocked_cpu;
    const wchar_t* osd_blocked_train;
    const wchar_t* osd_blocked_focus;
    const wchar_t* osd_blocked_prefix;
    const wchar_t* osd_active_prefix;
    const wchar_t* osd_rollback;
    const wchar_t* osd_focus_lost;
    const wchar_t* active_in;
    const wchar_t* active_f2_hint;
    const wchar_t* error_save_bin;
    const wchar_t* log_restored;
    const wchar_t* log_active;
    const wchar_t* log_blocked;
};

inline const Strings& getStrings(UiLang lang) noexcept {
    static const Strings kEnUS = {
        L"EN-US",
        L"X99 FPS OPT",
        L"E5 v4 Platform",
        L"TRAIN",
        L"TRAINING...",
        L"SAVE BIN",
        L"ACTIVATE (or F1)",
        L"RESTORE (F2)",
        L"Beep F1/F2 + OSD Overlay",
        L"Reversible 1ms timer",
        L"AUTO (detect game)",
        L"Use all physical cores (e.g. 14 on 2680 v4)",
        L"Target CPU-Z (no maximize)",
        L"10 min",
        L"15 min",
        L"30 min",
        L"Ready to train",
        L"Ready to start training",
        L"Initializing adaptive calibration...",
        L"Preparing CPU, cache, memory and OS checks",
        L"Profile created successfully!",
        L"X99_OPT_PROFILE.bin saved and ready for F1",
        L"Training cancelled",
        L"No existing files were corrupted",
        L"Training failed",
        L"Check free disk space and try again",
        L"Click TRAIN to generate X99_OPT_PROFILE.bin. Then press F1 in-game.",
        L"Disabled. Previous scheduling hints restored.",
        L"Unsupported CPU (requires E5-26xx/46xx v4 class with 10-22 active cores).",
        L"Please wait for training to finish.",
        L"Bring your game to the foreground and press F1.",
        L"Apply blocked. Nothing was modified.",
        L"X99_OPT_PROFILE.bin is already saved and valid (CRC32 OK).",
        L"No trained profile yet. Click TRAIN first.",
        L"Profile saved to X99_OPT_PROFILE.bin + X99_OPT_REPORT.txt!",
        L"Training is already running.",
        L"Unified training started. Do not close the window until finished.",
        L"Profile completed and saved! Open your game and press F1 (or enable AUTO).",
        L"Training cancelled.",
        L"Training failed. Check free disk space and try again.",
        L"Game lost focus; previous settings restored automatically.",
        L"Automatic rollback triggered by detected regression.",
        L"Admin OK  |  9 specialized profiles  |  Zero MSR/EXE/clock edits  |  100% reversible (F2).",
        L"Tip: run as Administrator so F1/F2 work in fullscreen or anti-cheat games.",
        L"CPU: ",
        L"Active cores: ",
        L"Active threads: ",
        L"SMT: ",
        L"MIXED",
        L"L3 Cache: ",
        L"Base: ",
        L"Current: ",
        L"Max: ",
        L"unreported",
        L"unavailable",
        L"Compatibility: E5 v4 class recognized + valid active topology",
        L"Compatibility: NOT CONFIRMED / unsupported SKU or topology",
        L"  |  Broadwell-EP E5 v4 Class",
        L"  |  INCOMPATIBLE",
        L"Profile (X99_OPT_PROFILE.bin): not trained yet. Click TRAIN.",
        L"OK",
        L"STALE",
        L"○ SHADERCPU RESTORED  |  F1 to activate",
        L"▲ F1 BLOCKED  |  Unsupported CPU",
        L"▲ F1 BLOCKED  |  Training in progress",
        L"▲ F1 BLOCKED  |  Focus the game window",
        L"▲ F1 BLOCKED  |  ",
        L"● SHADERCPU ACTIVE  |  ",
        L"○ SHADERCPU ROLLBACK  |  Regression detected",
        L"○ SHADERCPU RESTORED  |  Game lost focus",
        L"ACTIVE on ",
        L" F2 restores.",
        L"Error saving BIN: ",
        L"RESTORED",
        L"ACTIVE",
        L"BLOCKED"
    };

    static const Strings kPtBR = {
        L"PT-BR",
        L"X99 FPS OPT",
        L"Plataforma E5 v4",
        L"TREINAR",
        L"TREINANDO...",
        L"SALVAR BIN",
        L"ATIVAR (ou F1)",
        L"RESTAURAR (F2)",
        L"Beep F1/F2 + Overlay OSD",
        L"Timer 1ms reversivel",
        L"AUTO (detectar jogo)",
        L"Usar todos os nucleos fisicos (ex.: 14 no 2680 v4)",
        L"Alvo CPU-Z (sem maximizar)",
        L"10 min",
        L"15 min",
        L"30 min",
        L"Pronto para treinar",
        L"Pronto para iniciar treinamento",
        L"Inicializando calibracao adaptativa...",
        L"Preparando testes de CPU, cache, memoria e Windows",
        L"Perfil criado com sucesso!",
        L"X99_OPT_PROFILE.bin salvo e pronto para F1",
        L"Treinamento cancelado",
        L"Nenhum arquivo existente foi corrompido",
        L"Falha no treinamento",
        L"Verifique espaco em disco e tente novamente",
        L"Clique em TREINAR para gerar o perfil X99_OPT_PROFILE.bin. Depois use F1 no jogo.",
        L"Desativado. Sugestoes anteriores restauradas.",
        L"CPU nao compativel (exige classe E5-26xx/46xx v4 com 10-22 nucleos ativos).",
        L"Aguarde o treinamento terminar.",
        L"Coloque o jogo em primeiro plano e pressione F1.",
        L"Aplicacao bloqueada. Nada foi alterado.",
        L"X99_OPT_PROFILE.bin ja esta salvo e validado (CRC32 OK).",
        L"Nenhum perfil treinado ainda. Clique em TREINAR primeiro.",
        L"Perfil salvo em X99_OPT_PROFILE.bin + X99_OPT_REPORT.txt!",
        L"Treinamento ja em andamento.",
        L"Treinamento unificado iniciado. Nao feche a janela ate concluir.",
        L"Perfil concluido e salvo! Abra o jogo e pressione F1 (ou ative AUTO).",
        L"Treinamento cancelado.",
        L"O treinamento falhou. Verifique espaco em disco e tente novamente.",
        L"Jogo perdeu o foco; ajustes restaurados automaticamente.",
        L"Rollback automatico acionado por regressao detectada.",
        L"Admin OK  |  9 perfis especializados  |  Zero MSR/EXE/clock edits  |  100% reversivel (F2).",
        L"Dica: execute como Administrador para F1/F2 funcionar em jogos com anti-cheat/tela cheia.",
        L"CPU: ",
        L"Nucleos ativos: ",
        L"Threads ativas: ",
        L"SMT: ",
        L"MISTO",
        L"Cache L3: ",
        L"Base: ",
        L"Atual: ",
        L"Maxima: ",
        L"nao reportada",
        L"indisponivel",
        L"Compatibilidade: classe E5 v4 reconhecida + topologia ativa valida",
        L"Compatibilidade: NAO CONFIRMADA / SKU ou topologia fora do suporte",
        L"  |  Classe Broadwell-EP E5 v4",
        L"  |  NAO COMPATIVEL",
        L"Perfil (X99_OPT_PROFILE.bin): nao treinado ainda. Clique em TREINAR.",
        L"OK",
        L"DESATUALIZADO",
        L"○ SHADERCPU RESTAURADO  |  F1 para ativar",
        L"▲ F1 BLOQUEADO  |  CPU fora do suporte",
        L"▲ F1 BLOQUEADO  |  Treinamento em andamento",
        L"▲ F1 BLOQUEADO  |  Coloque o jogo em foco",
        L"▲ F1 BLOQUEADO  |  ",
        L"● SHADERCPU ATIVO  |  ",
        L"○ SHADERCPU ROLLBACK  |  Regressao detectada",
        L"○ SHADERCPU RESTAURADO  |  Jogo perdeu foco",
        L"ATIVO em ",
        L" F2 restaura.",
        L"Erro ao salvar BIN: ",
        L"RESTAURADO",
        L"ATIVO",
        L"BLOQUEADO"
    };

    static const Strings kEsES = {
        L"ES-ES",
        L"X99 FPS OPT",
        L"Plataforma E5 v4",
        L"ENTRENAR",
        L"ENTRENANDO...",
        L"GUARDAR BIN",
        L"ACTIVAR (o F1)",
        L"RESTAURAR (F2)",
        L"Beep F1/F2 + Overlay OSD",
        L"Temporizador 1ms reversible",
        L"AUTO (detectar juego)",
        L"Usar todos los nucleos fisicos (ej. 14 en 2680 v4)",
        L"Objetivo CPU-Z (sin maximizar)",
        L"10 min",
        L"15 min",
        L"30 min",
        L"Listo para entrenar",
        L"Listo para iniciar entrenamiento",
        L"Inicializando calibracion adaptativa...",
        L"Preparando pruebas de CPU, cache, memoria y Windows",
        L"Perfil creado con exito!",
        L"X99_OPT_PROFILE.bin guardado y listo para F1",
        L"Entrenamiento cancelado",
        L"Ningun archivo existente fue modificado",
        L"Error en el entrenamiento",
        L"Verifique el espacio en disco e intente nuevamente",
        L"Haga clic en ENTRENAR para generar X99_OPT_PROFILE.bin. Luego use F1 en el juego.",
        L"Desactivado. Sugerencias anteriores restauradas.",
        L"CPU no compatible (requiere clase E5-26xx/46xx v4 con 10-22 nucleos activos).",
        L"Espere a que termine el entrenamiento.",
        L"Coloque el juego en primer plano y presione F1.",
        L"Aplicacion bloqueada. No se modifico nada.",
        L"X99_OPT_PROFILE.bin ya esta guardado y validado (CRC32 OK).",
        L"Aun no hay perfil entrenado. Haga clic en ENTRENAR primero.",
        L"Perfil guardado en X99_OPT_PROFILE.bin + X99_OPT_REPORT.txt!",
        L"El entrenamiento ya esta en curso.",
        L"Entrenamiento unificado iniciado. No cierre la ventana hasta finalizar.",
        L"Perfil completado y guardado! Abra su juego y presione F1 (o active AUTO).",
        L"Entrenamiento cancelado.",
        L"El entrenamiento fallo. Verifique el espacio en disco e intente nuevamente.",
        L"El juego perdio el foco; ajustes restaurados automaticamente.",
        L"Rollback automatico activado por regresion detectada.",
        L"Admin OK  |  9 perfiles especializados  |  Cero cambios MSR/EXE/clock  |  100% reversible (F2).",
        L"Consejo: ejecute como Administrador para que F1/F2 funcionen en pantalla completa.",
        L"CPU: ",
        L"Nucleos activos: ",
        L"Hilos activos: ",
        L"SMT: ",
        L"MIXTO",
        L"Cache L3: ",
        L"Base: ",
        L"Actual: ",
        L"Maxima: ",
        L"no reportada",
        L"no disponible",
        L"Compatibilidad: clase E5 v4 reconocida + topologia activa valida",
        L"Compatibilidad: NO CONFIRMADA / SKU o topologia no soportada",
        L"  |  Clase Broadwell-EP E5 v4",
        L"  |  NO COMPATIBLE",
        L"Perfil (X99_OPT_PROFILE.bin): sin entrenar. Haga clic en ENTRENAR.",
        L"OK",
        L"DESACTUALIZADO",
        L"○ SHADERCPU RESTAURADO  |  F1 para activar",
        L"▲ F1 BLOQUEADO  |  CPU no soportada",
        L"▲ F1 BLOQUEADO  |  Entrenamiento en curso",
        L"▲ F1 BLOQUEADO  |  Enfoque la ventana del juego",
        L"▲ F1 BLOQUEADO  |  ",
        L"● SHADERCPU ACTIVO  |  ",
        L"○ SHADERCPU ROLLBACK  |  Regresion detectada",
        L"○ SHADERCPU RESTAURADO  |  Juego sin foco",
        L"ACTIVO en ",
        L" F2 restaura.",
        L"Error al guardar BIN: ",
        L"RESTAURADO",
        L"ACTIVO",
        L"BLOQUEADO"
    };

    static const Strings kZhCN = {
        L"ZH-CN",
        L"X99 FPS OPT",
        L"E5 v4 平台",
        L"开始训练",
        L"训练中...",
        L"保存 BIN",
        L"启用 (或 F1)",
        L"恢复 (F2)",
        L"F1/F2 提示音 + OSD 叠加",
        L"可逆 1ms 定时器",
        L"自动 (检测游戏)",
        L"使用全部物理核心 (如 2680 v4 的 14 核)",
        L"目标 CPU-Z (无需最大化)",
        L"10 分钟",
        L"15 分钟",
        L"30 分钟",
        L"准备训练",
        L"准备开始训练",
        L"正在初始化自适应校准...",
        L"正在准备 CPU、缓存、内存与系统测试",
        L"配置已成功生成！",
        L"X99_OPT_PROFILE.bin 已保存，可按 F1 启用",
        L"训练已取消",
        L"未损坏任何现有文件",
        L"训练失败",
        L"请检查磁盘空间后重试",
        L"点击“开始训练”生成 X99_OPT_PROFILE.bin，然后在游戏中按 F1。",
        L"已禁用。之前的调度建议已恢复。",
        L"不支持的 CPU（需要 10-22 个活动核心的 E5-26xx/46xx v4 类别）。",
        L"请等待训练完成。",
        L"请将游戏窗口置于前台并按 F1。",
        L"应用被阻止，未进行任何更改。",
        L"X99_OPT_PROFILE.bin 已保存且校验通过 (CRC32 OK)。",
        L"尚未训练配置，请先点击“开始训练”。",
        L"配置已保存至 X99_OPT_PROFILE.bin + X99_OPT_REPORT.txt！",
        L"训练正在进行中。",
        L"已开始统一训练，请勿在完成前关闭窗口。",
        L"配置已完成并保存！打开游戏后按 F1（或启用自动模式）。",
        L"训练已取消。",
        L"训练失败，请检查磁盘空间后重试。",
        L"游戏失去焦点，已自动恢复默认设置。",
        L"检测到性能回退，已自动触发回滚。",
        L"管理员权限正常  |  9 种专用配置  |  零 MSR/EXE/超频修改  |  100% 可逆 (F2)。",
        L"提示：建议以管理员身份运行，以便在全屏或反作弊游戏中正常使用 F1/F2。",
        L"处理器: ",
        L"活动核心: ",
        L"活动线程: ",
        L"SMT: ",
        L"混合",
        L"L3 缓存: ",
        L"基准: ",
        L"当前: ",
        L"最大: ",
        L"未报告",
        L"不可用",
        L"兼容性: 已识别 E5 v4 类别且活动拓扑有效",
        L"兼容性: 未确认 / 不支持的型号或拓扑",
        L"  |  Broadwell-EP E5 v4 类别",
        L"  |  不兼容",
        L"配置 (X99_OPT_PROFILE.bin): 尚未训练，请点击“开始训练”。",
        L"正常",
        L"已过期",
        L"○ SHADERCPU 已恢复  |  按 F1 启用",
        L"▲ F1 已阻止  |  不支持的 CPU",
        L"▲ F1 已阻止  |  正在训练中",
        L"▲ F1 已阻止  |  请先聚焦游戏窗口",
        L"▲ F1 已阻止  |  ",
        L"● SHADERCPU 已启用  |  ",
        L"○ SHADERCPU 已回滚  |  检测到性能回退",
        L"○ SHADERCPU 已恢复  |  游戏失去焦点",
        L"已应用于 ",
        L" 按 F2 恢复。",
        L"保存 BIN 失败: ",
        L"已恢复",
        L"已启用",
        L"已阻止"
    };

    switch (lang) {
    case UiLang::PtBR: return kPtBR;
    case UiLang::EsES: return kEsES;
    case UiLang::ZhCN: return kZhCN;
    case UiLang::EnUS:
    default:           return kEnUS;
    }
}

} // namespace i18n
} // namespace shadercpu

#endif
