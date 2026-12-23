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
    T_TrayInstall,    // tray menu: install update (printf: %d.%d.%d)
    T_TrayExit,       // tray menu: exit
    T_BalloonTitle,   // tray balloon title
    T_BalloonDownloading, // balloon: downloading update (printf: %d.%d.%d)
    T_BalloonInstalling,  // balloon: downloaded, installer running
    T_BalloonDlFailed,    // balloon: download failed
    T_Language,       // Settings submenu label
    T_AddStrip,       // "+" button tooltip (input group)
    T_RemoveStrip,    // "-" button tooltip (input group)
    T_AddOutStrip,    // "+" button tooltip (output group)
    T_RemoveOutStrip, // "-" button tooltip (output group)
    T_AddAllStrips,   // right-click on "+" (input group)
    T_AddAllOutStrips,// right-click on "+" (output group)
    T_MenuFile,
    T_MenuSettings,
    T_MenuSkin,
    T_MenuHelp,
    T_SaveConfig,
    T_LoadConfig,
    T_RenameCards,
    T_StartWithWindows,
    T_Panic,
    T_SkinDefault,
    T_PatchFiles,
    T_AllFiles,
    T_UdpBusy,
    T_AdvancedControl,
    T_INBufferSize,
    T_OUTBufferSize,
    T_SampleRate,
    T_AutoDetect,
    T_Apply,
    T_Cancel,
    T_AdvancedHint,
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
    { L"New version available: v%d.%d.%d (installed: %ls).\n\nDownload and install now?",
      L"Nova versão disponível: v%d.%d.%d (instalada: %ls).\n\nBaixar e instalar agora?",
      L"Nueva versión disponible: v%d.%d.%d (instalada: %ls).\n\n¿Descargar e instalar ahora?",
      L"Nouvelle version disponible : v%d.%d.%d (installée : %ls).\n\nTélécharger et installer maintenant ?",
      L"Neue Version verfügbar: v%d.%d.%d (installiert: %ls).\n\nJetzt herunterladen und installieren?",
      L"Доступна новая версия: v%d.%d.%d (установлена: %ls).\n\nСкачать и установить сейчас?",
      L"发现新版本：v%d.%d.%d（当前安装：%ls）。\n\n现在下载并安装吗？",
      L"新しいバージョンがあります：v%d.%d.%d（インストール済み：%ls）。\n\n今すぐダウンロードしてインストールしますか？",
      L"يوجد إصدار جديد: v%d.%d.%d (المثبّت: %ls).\n\nالتنزيل والتثبيت الآن؟",
      L"नया संस्करण उपलब्ध: v%d.%d.%d (इंस्टॉल्ड: %ls)।\n\nअभी डाउनलोड और इंस्टॉल करें?" },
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
    // T_TrayInstall (printf: version %d.%d.%d)
    { L"Install update v%d.%d.%d", L"Instalar atualização v%d.%d.%d", L"Instalar actualización v%d.%d.%d",
      L"Installer la mise à jour v%d.%d.%d", L"Update v%d.%d.%d installieren", L"Установить обновление v%d.%d.%d",
      L"安装更新 v%d.%d.%d", L"アップデート v%d.%d.%d をインストール", L"تثبيت التحديث v%d.%d.%d",
      L"अपडेट v%d.%d.%d इंस्टॉल करें" },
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
    // T_BalloonDownloading (printf: version %d.%d.%d)
    { L"Downloading update v%d.%d.%d...", L"Baixando atualização v%d.%d.%d...",
      L"Descargando actualización v%d.%d.%d...", L"Téléchargement de la mise à jour v%d.%d.%d...",
      L"Update v%d.%d.%d wird heruntergeladen...", L"Загрузка обновления v%d.%d.%d...",
      L"正在下载更新 v%d.%d.%d…", L"アップデート v%d.%d.%d をダウンロード中…",
      L"جارٍ تنزيل التحديث v%d.%d.%d...", L"अपडेट v%d.%d.%d डाउनलोड हो रहा है..." },
    // T_BalloonInstalling
    { L"Update downloaded. Installing now - Patchb@y will restart automatically.",
      L"Atualização baixada. Instalando agora - o Patchb@y vai reiniciar sozinho.",
      L"Actualización descargada. Instalando ahora - Patchb@y se reiniciará solo.",
      L"Mise à jour téléchargée. Installation en cours - Patchb@y va redémarrer automatiquement.",
      L"Update heruntergeladen. Installation läuft - Patchb@y startet automatisch neu.",
      L"Обновление загружено. Установка - Patchb@y перезапустится автоматически.",
      L"更新已下载，正在安装 - Patchb@y 将自动重启。",
      L"アップデートをダウンロードしました。インストール中 - Patchb@y は自動的に再起動します。",
      L"تم تنزيل التحديث. جارٍ التثبيت الآن - سيعيد Patchb@y التشغيل تلقائياً.",
      L"अपडेट डाउनलोड हो गया। अब इंस्टॉल हो रहा है - Patchb@y अपने आप रीस्टार्ट होगा।" },
    // T_BalloonDlFailed
    { L"Could not download the update (offline?). Try again later via the tray menu.",
      L"Não foi possível baixar a atualização (sem internet?). Tente de novo depois pelo menu do tray.",
      L"No se pudo descargar la actualización (¿sin conexión?). Inténtelo de nuevo desde el menú de la bandeja.",
      L"Impossible de télécharger la mise à jour (hors ligne ?). Réessayez plus tard depuis le menu de la barre d'état.",
      L"Update konnte nicht geladen werden (offline?). Später über das Tray-Menü erneut versuchen.",
      L"Не удалось загрузить обновление (нет сети?). Повторите позже через меню трея.",
      L"无法下载更新（可能已离线）。请稍后从托盘菜单重试。",
      L"アップデートをダウンロードできませんでした（オフライン？）。トレイメニューから後でお試しください。",
      L"تعذّر تنزيل التحديث (غير متصل؟). حاول لاحقاً من قائمة شريط النظام.",
      L"अपडेट डाउनलोड नहीं हो सका (ऑफलाइन?)। बाद में ट्रे मेन्यू से फिर कोशिश करें।" },
    // T_Language
    { L"Language", L"Idioma", L"Idioma", L"Langue",
      L"Sprache", L"Язык", L"语言", L"言語",
      L"اللغة", L"भाषा" },
    // T_AddStrip
    { L"Add input channel (right-click: add all)", L"Adicionar canal de entrada (botão direito: adicionar todos)",
      L"Agregar canal de entrada (clic derecho: agregar todos)", L"Ajouter une entrée (clic droit : tout ajouter)",
      L"Eingangskanal hinzufügen (Rechtsklick: alle hinzufügen)", L"Добавить входной канал (ПКМ: добавить все)",
      L"添加输入通道（右键：全部添加）", L"入力チャンネルを追加（右クリック：すべて追加）",
      L"إضافة قناة إدخال (زر أيمن: إضافة الكل)", L"इनपुट चैनल जोड़ें (राइट-क्लिक: सभी जोड़ें)" },
    // T_RemoveStrip
    { L"Remove last input channel", L"Remover o último canal de entrada",
      L"Quitar el último canal de entrada", L"Supprimer la dernière entrée",
      L"Letzten Eingangskanal entfernen", L"Удалить последний входной канал",
      L"移除最后一个输入通道", L"最後の入力チャンネルを削除",
      L"إزالة قناة الإدخال الأخيرة", L"आखिरी इनपुट चैनल हटाएं" },
    // T_AddOutStrip
    { L"Add output channel (right-click: add all)", L"Adicionar canal de saída (botão direito: adicionar todos)",
      L"Agregar canal de salida (clic derecho: agregar todos)", L"Ajouter une sortie (clic droit : tout ajouter)",
      L"Ausgangskanal hinzufügen (Rechtsklick: alle hinzufügen)", L"Добавить выходной канал (ПКМ: добавить все)",
      L"添加输出通道（右键：全部添加）", L"出力チャンネルを追加（右クリック：すべて追加）",
      L"إضافة قناة إخراج (زر أيمن: إضافة الكل)", L"आउटपुट चैनल जोड़ें (राइट-क्लिक: सभी जोड़ें)" },
    // T_RemoveOutStrip
    { L"Remove last output channel", L"Remover o último canal de saída",
      L"Quitar el último canal de salida", L"Supprimer la dernière sortie",
      L"Letzten Ausgangskanal entfernen", L"Удалить последний выходной канал",
      L"移除最后一个输出通道", L"最後の出力チャンネルを削除",
      L"إزالة قناة الإخراج الأخيرة", L"आखिरी आउटपुट चैनल हटाएं" },
    // T_AddAllStrips
    { L"Add all input channel pairs", L"Adicionar todos os pares de entrada",
      L"Agregar todos los pares de entrada", L"Ajouter toutes les paires d'entrée",
      L"Alle Eingangskanalpaare hinzufügen", L"Добавить все пары входных каналов",
      L"添加所有输入声道对", L"すべての入力チャンネルペアを追加",
      L"إضافة جميع أزواج قنوات الإدخال", L"सभी इनपुट चैनल जोड़े जोड़ें" },
    // T_AddAllOutStrips
    { L"Add all output channel pairs", L"Adicionar todos os pares de saída",
      L"Agregar todos los pares de salida", L"Ajouter toutes les paires de sortie",
      L"Alle Ausgangskanalpaare hinzufügen", L"Добавить все пары выходных каналов",
      L"添加所有输出声道对", L"すべての出力チャンネルペアを追加",
      L"إضافة جميع أزواج قنوات الإخراج", L"सभी आउटपुट चैनल जोड़े जोड़ें" },
    // T_MenuFile
    { L"File", L"Arquivo", L"Archivo", L"Fichier", L"Datei", L"Файл", L"文件", L"ファイル", L"ملف", L"फ़ाइल" },
    // T_MenuSettings
    { L"Settings", L"Configurações", L"Ajustes", L"Réglages", L"Einstellungen", L"Настройки", L"设置", L"設定", L"الإعدادات", L"सेटिंग्स" },
    // T_MenuSkin
    { L"Skin", L"Aparência", L"Apariencia", L"Apparence", L"Design", L"Оформление", L"皮肤", L"スキン", L"المظهر", L"स्किन" },
    // T_MenuHelp
    { L"Help", L"Ajuda", L"Ayuda", L"Aide", L"Hilfe", L"Справка", L"帮助", L"ヘルプ", L"مساعدة", L"सहायता" },
    // T_SaveConfig
    { L"Save Config", L"Salvar configuração", L"Guardar configuración", L"Enregistrer la configuration",
      L"Konfiguration speichern", L"Сохранить конфигурацию", L"保存配置", L"設定を保存", L"حفظ الإعداد", L"कॉन्फ़िग सहेजें" },
    // T_LoadConfig
    { L"Load Config", L"Carregar configuração", L"Cargar configuración", L"Charger une configuration",
      L"Konfiguration laden", L"Загрузить конфигурацию", L"加载配置", L"設定を読み込む", L"تحميل الإعداد", L"कॉन्फ़िग लोड करें" },
    // T_RenameCards
    { L"Rename Soundcards", L"Renomear placas de som", L"Renombrar tarjetas de sonido", L"Renommer les cartes son",
      L"Soundkarten umbenennen", L"Переименовать звуковые карты", L"重命名声卡", L"サウンドカードの名前を変更", L"إعادة تسمية بطاقات الصوت", L"साउंड कार्ड का नाम बदलें" },
    // T_StartWithWindows
    { L"Start with Windows", L"Iniciar com o Windows", L"Iniciar con Windows", L"Démarrer avec Windows",
      L"Mit Windows starten", L"Запускать с Windows", L"开机时启动", L"Windows と同時に起動", L"البدء مع ويندوز", L"Windows के साथ शुरू करें" },
    // T_Panic
    { L"Panic / Restart", L"Pânico / Reiniciar", L"Pánico / Reiniciar", L"Panique / Redémarrer",
      L"Panik / Neustart", L"Паника / Перезапуск", L"紧急重启", L"パニック / 再起動", L"طوارئ / إعادة تشغيل", L"पैनिक / रीस्टार्ट" },
    // T_SkinDefault
    { L"Default", L"Padrão", L"Predeterminado", L"Par défaut", L"Standard", L"По умолчанию", L"默认", L"標準", L"افتراضي", L"डिफ़ॉल्ट" },
    // T_PatchFiles
    { L"Patchbay Files", L"Arquivos Patchbay", L"Archivos Patchbay", L"Fichiers Patchbay", L"Patchbay-Dateien",
      L"Файлы Patchbay", L"Patchbay 文件", L"Patchbay ファイル", L"ملفات Patchbay", L"Patchbay फ़ाइलें" },
    // T_AllFiles
    { L"All Files", L"Todos os arquivos", L"Todos los archivos", L"Tous les fichiers", L"Alle Dateien",
      L"Все файлы", L"所有文件", L"すべてのファイル", L"كل الملفات", L"सभी फ़ाइलें" },
    // T_UdpBusy
    { L"(UDP busy)", L"(UDP ocupada)", L"(UDP ocupado)", L"(UDP occupé)", L"(UDP belegt)",
      L"(UDP занят)", L"（UDP 占用）", L"（UDP 使用中）", L"(UDP مشغول)", L"(UDP व्यस्त)" },
    // T_AdvancedControl
    { L"Advanced Control", L"Controle Avançado", L"Control Avanzado", L"Contrôle Avancé",
      L"Erweiterte Steuerung", L"Расширенные настройки", L"高级控制", L"詳細設定",
      L"التحكم المتقدم", L"उन्नत नियंत्रण" },
    // T_INBufferSize
    { L"IN Buffer (frames)", L"Buffer IN (frames)", L"Buffer IN (frames)", L"Buffer IN (frames)",
      L"IN Puffer (Frames)", L"Буфер IN (кадров)", L"IN 缓冲区 (帧)", L"IN バッファ (フレーム)",
      L"مخزن IN (إطارات)", L"IN बफर (फ्रेम)" },
    // T_OUTBufferSize
    { L"OUT Buffer (frames)", L"Buffer OUT (frames)", L"Buffer OUT (frames)", L"Buffer OUT (frames)",
      L"OUT Puffer (Frames)", L"Буфер OUT (кадров)", L"OUT 缓冲区 (帧)", L"OUT バッファ (フレーム)",
      L"مخزن OUT (إطارات)", L"OUT बफर (फ्रेम)" },
    // T_SampleRate
    { L"Sample Rate (Hz)", L"Taxa de Amostragem (Hz)", L"Frecuencia de Muestreo (Hz)", L"Fréquence d'échantillonnage (Hz)",
      L"Abtastrate (Hz)", L"Частота дискретизации (Гц)", L"采样率 (Hz)", L"サンプルレート (Hz)",
      L"معدل العينة (هرتز)", L"नमूना दर (Hz)" },
    // T_AutoDetect
    { L"Auto", L"Auto", L"Auto", L"Auto",
      L"Auto", L"Авто", L"自动", L"自動",
      L"تلقائي", L"स्वचालित" },
    // T_Apply
    { L"Apply", L"Aplicar", L"Aplicar", L"Appliquer",
      L"Anwenden", L"Применить", L"应用", L"適用",
      L"تطبيق", L"लागू करें" },
    // T_Cancel
    { L"Cancel", L"Cancelar", L"Cancelar", L"Annuler",
      L"Abbrechen", L"Отмена", L"取消", L"キャンセル",
      L"إلغاء", L"रद्द करें" },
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
