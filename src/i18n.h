#pragma once

// i18n — tiny translation table for Patchb@y.
//
// The tray and the mixer panel live in the same process (PatchbayTray.exe),
// so one global language index serves both: the tray rebuilds its menu on
// every right-click, the panel repaints on InvalidateRect.
//
// Language 0 (English) is the built-in default; the chosen language is
// persisted under HKCU\Software\Patchbay\Language (DWORD). Save it with the
// existing SaveUiPref(L"Language", g_lang).
//
// File is UTF-8 with BOM and every target compiles with /utf-8.

#include <windows.h>

constexpr int kLangCount = 10;
inline int g_lang = 0; // 0 = English (default when the registry key is absent)

// Native display names, shown in the Settings > Language submenu.
inline const wchar_t* const kLangNames[kLangCount] = {
    L"English", L"Português", L"Español", L"Français", L"Deutsch",
    L"Русский", L"中文", L"日本語", L"العربية", L"हिन्दी",
};

// String ids. Columns of kStrings follow kLangNames order:
// 0 English, 1 Português, 2 Español, 3 Français, 4 Deutsch,
// 5 Русский, 6 中文, 7 日本語, 8 العربية, 9 हिन्दी
enum {
    T_ChooseReturn,   // device button: RETURN strip with no device picked
    T_ChooseIn,       // device button: input strip with no device picked
    T_ChooseOut,      // device button: output strip with no device picked
    T_HintFader0db,   // top-right hint text
    T_None,           // device picker: no device
    T_ComingSoon,     // Help menu placeholder
    T_UpdNew,         // update dialog body (printf format: %d.%d.%d, %ls)
    T_UpdLatest,      // update dialog: already up to date
    T_UpdFail,        // update dialog: check failed
    T_UpdTitle,       // update dialog title
    T_TrayOpen,       // tray menu: open panel
    T_TrayCheck,      // tray menu: check for updates
    T_TrayExit,       // tray menu: exit
    T_BalloonTitle,   // tray balloon title
    T_BalloonBody,    // tray balloon body
    T_Language,       // Settings submenu label
    T_StringCount
};

inline const wchar_t* const kStrings[T_StringCount][kLangCount] = {
    // T_ChooseReturn
    { L"Choose RETURN", L"Escolher RETURN", L"Elegir RETURN", L"Choisir RETURN",
      L"RETURN wählen", L"Выбрать RETURN", L"选择 RETURN", L"RETURN を選択",
      L"اختيار RETURN", L"RETURN चुनें" },
    // T_ChooseIn
    { L"Choose IN", L"Escolher IN", L"Elegir IN", L"Choisir IN",
      L"IN wählen", L"Выбрать IN", L"选择 IN", L"IN を選択",
      L"اختيار IN", L"IN चुनें" },
    // T_ChooseOut
    { L"Choose OUT", L"Escolher OUT", L"Elegir OUT", L"Choisir OUT",
      L"OUT wählen", L"Выбрать OUT", L"选择 OUT", L"OUT を選択",
      L"اختيار OUT", L"OUT चुनें" },
    // T_HintFader0db
    { L"Double-click fader = 0dB", L"Duplo-clique no fader = 0dB",
      L"Doble clic en el fader = 0dB", L"Double-clic sur le fader = 0dB",
      L"Doppelklick auf Fader = 0dB", L"Двойной клик по фейдеру = 0dB",
      L"双击推子 = 0dB", L"フェーダーをダブルクリック = 0dB",
      L"نقر مزدوج على المؤشر = 0dB", L"फेडर पर डबल-क्लिक = 0dB" },
    // T_None
    { L"(None)", L"(Nenhum)", L"(Ninguno)", L"(Aucun)",
      L"(Keine)", L"(Нет)", L"(无)", L"(なし)",
      L"(بدون)", L"(कोई नहीं)" },
    // T_ComingSoon
    { L"Coming soon", L"Em breve", L"Próximamente", L"Bientôt",
      L"Demnächst", L"Скоро", L"敬请期待", L"準備中",
      L"قريباً", L"जल्द आ रहा है" },
    // T_UpdNew (printf format: remote version %d.%d.%d, installed %ls)
    { L"New version available: v%d.%d.%d (installed: %ls).\n\nOpen the releases page now?",
      L"Nova versão disponível: v%d.%d.%d (instalada: %ls).\n\nAbrir a página de releases agora?",
      L"Nueva versión disponible: v%d.%d.%d (instalada: %ls).\n\n¿Abrir la página de releases ahora?",
      L"Nouvelle version disponible : v%d.%d.%d (installée : %ls).\n\nOuvrir la page des releases maintenant ?",
      L"Neue Version verfügbar: v%d.%d.%d (installiert: %ls).\n\nRelease-Seite jetzt öffnen?",
      L"Доступна новая версия: v%d.%d.%d (установлена: %ls).\n\nОткрыть страницу загрузок сейчас?",
      L"发现新版本：v%d.%d.%d（当前安装：%ls）。\n\n现在打开发布页吗？",
      L"新しいバージョンがあります：v%d.%d.%d（インストール済み：%ls）。\n\nリリースページを開きますか？",
      L"يوجد إصدار جديد: v%d.%d.%d (المثبّت: %ls).\n\nفتح صفحة الإصدارات الآن؟",
      L"नया संस्करण उपलब्ध: v%d.%d.%d (इंस्टॉल्ड: %ls)।\n\nरिलीज़ पेज अभी खोलें?" },
    // T_UpdLatest
    { L"You are already on the latest version.",
      L"Você já está na versão mais recente.",
      L"Ya tienes la versión más reciente.",
      L"Vous utilisez déjà la dernière version.",
      L"Sie verwenden bereits die neueste Version.",
      L"У вас уже установлена последняя версия.",
      L"您已经是最新版本。",
      L"最新バージョンを使用中です。",
      L"أنت تستخدم بالفعل أحدث إصدار.",
      L"आप पहले से ही नवीनतम संस्करण पर हैं।" },
    // T_UpdFail
    { L"Could not check for updates right now (no access to GitHub).",
      L"Não foi possível verificar atualizações agora (sem acesso ao GitHub).",
      L"No se pudo verificar actualizaciones ahora (sin acceso a GitHub).",
      L"Impossible de vérifier les mises à jour pour le moment (accès à GitHub indisponible).",
      L"Update-Prüfung derzeit nicht möglich (kein Zugriff auf GitHub).",
      L"Не удалось проверить обновления (нет доступа к GitHub).",
      L"暂时无法检查更新（无法访问 GitHub）。",
      L"現在アップデートを確認できません（GitHub にアクセスできません）。",
      L"تعذّر التحقق من التحديثات الآن (لا يوجد وصول إلى GitHub).",
      L"अभी अपडेट की जांच नहीं हो सकी (GitHub तक पहुंच नहीं)।" },
    // T_UpdTitle
    { L"Patchb@y - Update", L"Patchb@y - Atualização", L"Patchb@y - Actualización",
      L"Patchb@y - Mise à jour", L"Patchb@y - Update", L"Patchb@y - Обновление",
      L"Patchb@y - 更新", L"Patchb@y - アップデート", L"Patchb@y - تحديث",
      L"Patchb@y - अपडेट" },
    // T_TrayOpen
    { L"Open Patchb@y", L"Abrir Patchb@y", L"Abrir Patchb@y", L"Ouvrir Patchb@y",
      L"Patchb@y öffnen", L"Открыть Patchb@y", L"打开 Patchb@y", L"Patchb@y を開く",
      L"فتح Patchb@y", L"Patchb@y खोलें" },
    // T_TrayCheck
    { L"Check for updates", L"Verificar atualizações", L"Buscar actualizaciones",
      L"Rechercher les mises à jour", L"Nach Updates suchen", L"Проверить обновления",
      L"检查更新", L"アップデートを確認", L"التحقق من التحديثات", L"अपडेट के लिए जांचें" },
    // T_TrayExit
    { L"Exit", L"Sair", L"Salir", L"Quitter",
      L"Beenden", L"Выход", L"退出", L"終了",
      L"خروج", L"बाहर निकलें" },
    // T_BalloonTitle
    { L"Patchb@y - update recommended", L"Patchb@y - atualização recomendada",
      L"Patchb@y - actualización recomendada", L"Patchb@y - mise à jour recommandée",
      L"Patchb@y - Update empfohlen", L"Patchb@y - рекомендуется обновление",
      L"Patchb@y - 建议更新", L"Patchb@y - アップデート推奨",
      L"Patchb@y - يوصى بالتحديث", L"Patchb@y - अपडेट अनुशंसित" },
    // T_BalloonBody
    { L"A newer version is available on GitHub. The update is recommended, not required. Click here to open the page.",
      L"Existe uma versão mais nova no GitHub. A atualização é recomendada, não obrigatória. Clique aqui para abrir a página.",
      L"Hay una versión más nueva en GitHub. La actualización es recomendada, no obligatoria. Haga clic aquí para abrir la página.",
      L"Une version plus récente est disponible sur GitHub. La mise à jour est recommandée, pas obligatoire. Cliquez ici pour ouvrir la page.",
      L"Eine neuere Version ist auf GitHub verfügbar. Das Update ist empfohlen, nicht erforderlich. Hier klicken, um die Seite zu öffnen.",
      L"На GitHub доступна более новая версия. Обновление рекомендуется, но не обязательно. Нажмите здесь, чтобы открыть страницу.",
      L"GitHub 上有更新的版本。建议更新，但非强制。点击此处打开页面。",
      L"GitHub に新しいバージョンがあります。アップデートは推奨されますが必須ではありません。ここをクリックしてページを開いてください。",
      L"يوجد إصدار أحدث على GitHub. التحديث موصى به وليس إلزامياً. انقر هنا لفتح الصفحة.",
      L"GitHub पर नया संस्करण उपलब्ध है। अपडेट अनुशंसित है, अनिवार्य नहीं। पेज खोलने के लिए यहाँ क्लिक करें।" },
    // T_Language
    { L"Language", L"Idioma", L"Idioma", L"Langue",
      L"Sprache", L"Язык", L"语言", L"言語",
      L"اللغة", L"भाषा" },
};

inline const wchar_t* TR(int id) { return kStrings[id][g_lang]; }

// Registry: HKCU\Software\Patchbay\Language (DWORD). Idempotent; called by
// both the tray (startup) and the panel (LoadUiPrefs).
inline void LoadLangPref() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Patchbay", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD v = 0, cb = sizeof(v);
        if (RegQueryValueExW(k, L"Language", nullptr, nullptr, (LPBYTE)&v, &cb) == ERROR_SUCCESS
            && v < (DWORD)kLangCount)
            g_lang = (int)v;
        RegCloseKey(k);
    }
}
