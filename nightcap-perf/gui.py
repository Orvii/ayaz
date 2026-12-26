import hashlib
import json
import math
import os
import secrets
import shutil
import sys
import time
from datetime import datetime
from pathlib import Path

try:
    from PySide6.QtCore import (
        QLocale,
        QPointF,
        QProcess,
        QRectF,
        QSettings,
        QStandardPaths,
        Qt,
        QTimer,
    )
    from PySide6.QtGui import (
        QColor,
        QFont,
        QIcon,
        QLinearGradient,
        QPainter,
        QPainterPath,
        QPen,
        QPixmap,
        QPolygonF,
    )
    from PySide6.QtWidgets import (
        QApplication,
        QCheckBox,
        QComboBox,
        QFileDialog,
        QFrame,
        QHBoxLayout,
        QLabel,
        QLineEdit,
        QListWidget,
        QListWidgetItem,
        QMessageBox,
        QPlainTextEdit,
        QProgressBar,
        QPushButton,
        QScrollArea,
        QStackedWidget,
        QToolTip,
        QVBoxLayout,
        QWidget,
    )
except ImportError:
    os.environ["NIGHTCAP_BASIC_MENU"] = "1"
    os.execv(sys.argv[1], [sys.argv[1]])

BIN = sys.argv[1]
# The Ayaz build, and the upstream package the compatibility profile opens.
APP = "io.github.Orvii.Ayaz"
UPSTREAM = "io.github.CoderDayton.nightcap"
BASE_VERSION = "0.6.1"
SHARE = Path.home() / ".local/share/ayaz"
BUNDLE = SHARE / "ayaz.flatpak"
SUMS = SHARE / "SHA256SUMS"
DATA = Path.home() / ".var/app" / APP
OLD_DATA = Path.home() / ".var/app" / UPSTREAM
# Ayaz builds before io.github.Orvii.Ayaz were a branch of the upstream ID.
# Until the new package is installed, the panel uses that install.
LEGACY = False


def data_dir():
    return OLD_DATA if LEGACY else DATA


def trace_file():
    return data_dir() / "cache/nightcap-perf.json"


CSV_FIELDS = [
    "time",
    "kind",
    "note",
    "round",
    "profile",
    "fps_target",
    "record",
    "antialiasing",
    "grass",
    "package",
    "fps",
    "low",
    "p99",
    "jitter",
    "frames",
    "ayaz_cpu",
    "discord_cpu",
    "openh264_cpu",
    "top_wait",
    "top_thread",
    "busy_threads",
    "gpu_avg",
    "gpu_peak",
    "vram_pct",
    "workers",
    "scale",
    "texture",
]


def split_record(text):
    """Separate the launcher's AYAZ_JSON line from the readable report."""
    shown, data = [], {}
    for line in text.splitlines():
        if line.startswith("AYAZ_JSON "):
            try:
                data = json.loads(line[len("AYAZ_JSON ") :])
            except ValueError:
                data = {}
        else:
            shown.append(line)
    return "\n".join(shown).strip(), data


def csv_row(entry):
    launch = entry.get("launch") or {}
    row = {
        **entry,
        **{
            k: launch.get(k)
            for k in (
                "fps_target",
                "record",
                "antialiasing",
                "grass",
                "workers",
                "scale",
                "texture",
                "package",
            )
        },
    }
    row["profile"] = launch.get("profile_name") or entry.get("profile", "")
    row["time"] = datetime.fromtimestamp(entry.get("time", 0)).isoformat(
        timespec="seconds"
    )
    return ["" if row.get(k) is None else row.get(k) for k in CSV_FIELDS]


STATE = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "ayaz"
HISTORY = STATE / "history.jsonl"
RELEASES = "https://api.github.com/repos/CoderDayton/nightcap/releases/latest"
# Copied from Nightcap: settings and the installed Roblox client. Sign-in
# data (auth, cookies, web view, Android app data) is never copied.
MIGRATE = """
set -eu
old=$1 new=$2
mkdir -p "$new/config/mocktail" "$new/data/mocktail"
if [ -f "$old/config/mocktail/config.yaml" ] && [ ! -e "$new/config/mocktail/config.yaml" ]; then
  cp -a "$old/config/mocktail/config.yaml" "$new/config/mocktail/"
fi
for item in payloads rbx_bin asset_overlay current.json update.json; do
  if [ -e "$old/data/mocktail/$item" ] && [ ! -e "$new/data/mocktail/$item" ]; then
    cp -a --reflink=auto "$old/data/mocktail/$item" "$new/data/mocktail/"
  fi
done
"""
C = QColor
center = Qt.AlignmentFlag.AlignCenter
AA = QPainter.RenderHint.Antialiasing
noPen = Qt.PenStyle.NoPen
mint = "#79efd1"
muted = "#a4acc4"
profiles = [
    ("Sabit FPS", "cap", "Ayaz", "Kareleri seçtiğin hedefe göre zamanlar."),
    ("Performans", "perf", "Ayaz", "Doku yükleme ve CPU optimizasyonları."),
    (
        "Otomatik",
        "auto",
        "Ayaz",
        "İşlemciye, video paylaşımına ve ekran kartı belleğine göre seçer.",
    ),
    ("Yayın", "share", "Ayaz", "Discord paylaşımı için CPU beklemesini azaltır."),
    ("Rekabetçi", "play", "Ayaz", "VSync kapalı. Görüntüde yırtılma olabilir."),
    ("Standart", "base", "Ayaz", "Mevcut grafik ayarlarını kullanır."),
    ("Uyumluluk", "fallback", "Kararlı", "Orijinal kararlı sürümle açar."),
    (
        "Maksimum FPS",
        "max",
        "Ayaz",
        "Direct Vulkan açık. VSync, FPS göstergesi ve panel FastFlag’leri kapalı.",
    ),
]
targets = [30, 45, 50, 60, 75, 90, 100, 120, 144, 165, 240]
WORKERS = ["auto", "1", "2", "3", "4", "5", "6", "7", "8"]
SCALES = [
    "native",
    "900-fsr",
    "720-fsr",
    "720-nis",
    "900-linear",
    "720-linear",
    "540-fsr",
    "540-linear",
]
TEXTURES = ["auto", "quality", "memory"]
TEXTURE_NAMES = ["Profil varsayılanı", "Önce doku kalitesi", "Önce FPS / bellek"]
WORKER_NAMES = ["Otomatik", *WORKERS[1:]]
SCALE_NAMES = [
    "Yerel (kapalı)",
    "900p FSR",
    "720p FSR",
    "720p NIS",
    "900p Linear",
    "720p Linear",
    "540p FSR",
    "540p Linear",
]
RECORD_MODES = {
    "perf": "perf-record",
    "share": "record",
    "play": "play-record",
    "auto": "auto-record",
    "base": "base-record",
    "max": "max-record",
}


def pick_lang():
    """AYAZ_LANG wins, then the saved choice, then the system language."""
    for value in (
        os.environ.get("AYAZ_LANG", ""),
        str(QSettings("Nightcap", "Performans").value("lang", "") or ""),
    ):
        if value in ("tr", "en"):
            return value
    return "tr" if QLocale.system().name().startswith("tr") else "en"


LANGS = ["tr", "en"]
LANG = pick_lang()
# Turkish UI text mapped to English. Text from the Rust binary is not translated.
EN = {
    # Window, tabs and status
    "Ayaz • Performans": "Ayaz • Performance",
    "Başlatıcı": "Launcher",
    "Ölçüm merkezi": "Measurements",
    "Hesap ve kurulum": "Account and setup",
    "Grafik ve CPU": "Graphics and CPU",
    "●   Hazır": "●   Ready",
    "●   Başlatılıyor": "●   Starting",
    "●   Oyun açık": "●   Game running",
    "●   Durum alınamadı": "●   Status unavailable",
    # Profiles
    "Sabit FPS": "Fixed FPS",
    "Kareleri seçtiğin hedefe göre zamanlar.": "Paces frames to the target you choose.",
    "Performans": "Performance",
    "Doku yükleme ve CPU optimizasyonları.": "Texture loading and CPU optimizations.",
    "Otomatik": "Automatic",
    "İşlemciye, video paylaşımına ve ekran kartı belleğine göre seçer.": "Picks based on available CPU, OpenH264 and single-card VRAM ≤4 GiB.",
    "Yayın": "Streaming",
    "Discord paylaşımı için CPU beklemesini azaltır.": "Reduces CPU waits for Discord screen sharing.",
    "Rekabetçi": "Competitive",
    "VSync kapalı. Görüntüde yırtılma olabilir.": "VSync off. Screen tearing may occur.",
    "Standart": "Standard",
    "Mevcut grafik ayarlarını kullanır.": "Uses your current graphics settings.",
    "Uyumluluk": "Compatibility",
    "Orijinal kararlı sürümle açar.": "Opens with the original stable release.",
    "Kararlı": "Stable",
    "Maksimum FPS": "Maximum FPS",
    "Maksimum FPS · V3": "Maximum FPS · V3",
    "Direct Vulkan açık. VSync, FPS göstergesi ve panel FastFlag’leri kapalı.": "Direct Vulkan on. VSync, FPS overlay and panel FastFlags off.",
    # Launcher page
    "▶    Oyunu başlat": "▶    Start game",
    "Oyun açık": "Game running",
    "Başlatılıyor…": "Starting…",
    "Kurulumu aç": "Open setup",
    "Oyun ayarları": "Game settings",
    "Performans profili": "Performance profile",
    "FPS HEDEFİ": "FPS TARGET",
    "Hedef kare süresi  {ms} ms": "Target frame time  {ms} ms",
    "FPS hedefi": "FPS target",
    "FPS hedefi   ·   Sabit FPS profilinde etkin": "FPS target   ·   Used by the Fixed FPS profile",
    "Kare sürelerini kaydet": "Record frame times",
    "Sunum iş parçacığını analiz et": "Profile the present thread",
    "Ölçüm merkezinde 15 saniye ölç. Analiz FPS’i etkileyebilir.": "Measure for 15 seconds in Measurements. Profiling may affect FPS.",
    "Önceki kaydın üzerine yazar.": "Overwrites the previous recording.",
    "Ölçüm için bu seçeneği aç.": "Turn this on to measure.",
    "Kayıt için Uyumluluk dışında bir profil seç.": "To record, pick a profile other than Compatibility.",
    "Son kayıt": "Last recording",
    "Ortalama FPS": "Average FPS",
    "En düşük %1": "1% low",
    "P99 kare süresi": "P99 frame time",
    "Kare kaydı aldığında grafik burada görünecek.": "The graph appears here once you record frames.",
    "Henüz geçerli bir kayıt yok.": "No valid recording yet.",
    "{n} kare aralığı   •   P99 − medyan  {jitter} ms": "{n} frame intervals   •   P99 − median  {jitter} ms",
    "%d.%m.%Y": "%Y-%m-%d",
    "Yeni kayıt": "New recording",
    "Son kayıt değiştirilecek. Devam edilsin mi?": "The last recording will be replaced. Continue?",
    "Başlatıcı çalıştırılamadı.": "Could not run the launcher.",
    # Measurement page
    "Performans ölçümü": "Performance measurement",
    "Oyunu aç ve aynı sahnede kal. Kare verisi için başlatırken kaydı etkinleştir.": "Start the game and stay in the same scene. For frame data, turn on recording when launching.",
    "15 saniye ölç": "Measure 15 seconds",
    "Discord paylaşımını karşılaştır": "Compare Discord sharing",
    "İptal": "Cancel",
    "Ölçüm sonuçları": "Results",
    "CPU ve kare süresi sonuçları burada görünecek.": "CPU and frame time results will appear here.",
    "CPU kullanımında %100 bir mantıksal işlemciyi temsil eder.": "In CPU usage, 100% equals one logical processor.",
    "Ölçüm geçmişi": "History",
    " (eski kurulum)": " (old install)",
    "Deneme notu, ör. Discord 720p30, FPS 90": "Trial note, e.g. Discord 720p30, FPS 90",
    "paylaşım kapalı": "sharing off",
    "paylaşım açık": "sharing on",
    "tek": "single",
    "Ölçüm geçmişini dışa aktar": "Export measurement history",
    "Dosya kaydedilemedi.": "Could not save the file.",
    "P99 − medyan (ms)": "P99 − median (ms)",
    "Ekran kartı (%)": "GPU (%)",
    "VRAM (%)": "VRAM (%)",
    "En yoğun iş parçacığı (%)": "Busiest thread (%)",
    "CPU sırası bekleme (%)": "CPU run queue wait (%)",
    "Seçilen iki kaydı karşılaştır": "Compare the two selected",
    "{when}   •   {profile}   •   {fps} FPS   •   %1 {low}   •   P99 {p99} ms": "{when}   •   {profile}   •   {fps} FPS   •   1% low {low}   •   P99 {p99} ms",
    "KAYIT KARŞILAŞTIRMASI": "RECORDING COMPARISON",
    "Önce: {before}   Sonra: {after}": "Before: {before}   After: {after}",
    "P99 kare süresi (ms)": "P99 frame time (ms)",
    "daha iyi": "better",
    "daha kötü": "worse",
    "aynı": "same",
    "Önce oyunu başlat. Oyun açıldığında ölçümü tekrar dene.": "Start the game first, then try measuring again.",
    "{n}. tur   •   Discord ekran paylaşımını kapat. Hazır olduğunda ölçümü başlat.": "Round {n}   •   Turn Discord screen sharing off. Start the round when ready.",
    "{n}. tur   •   Discord ekran paylaşımını aç. Hazır olduğunda ölçümü başlat.": "Round {n}   •   Turn Discord screen sharing on. Start the round when ready.",
    "Turu başlat": "Start round",
    "Oyuna dön. Ölçüm 5 saniye sonra başlayacak.": "Switch to the game. Measuring starts in 5 seconds.",
    "Oyuna dön. Ölçüme {n} saniye kaldı.": "Switch to the game. Measuring starts in {n} seconds.",
    "Ölçüm sürüyor   •   {n} saniye kaldı.": "Measuring   •   {n} seconds left.",
    "PAYLAŞIM KAPALI": "SHARING OFF",
    "PAYLAŞIM AÇIK": "SHARING ON",
    "TEK ÖLÇÜM": "SINGLE MEASUREMENT",
    "Ölçüm başarısız.": "Measurement failed.",
    "Ölçüm tamamlandı. Sonuçları aşağıda inceleyebilirsin.": "Measurement complete. See the results below.",
    "Ölçüm iptal edildi.": "Measurement cancelled.",
    # FastFlag page
    "Grafik seçenekleri": "Graphics options",
    "Ek ayar yok": "No extra settings",
    "Sonraki başlatmada uygulanacak": "Applies on next launch",
    "Doku ve ölçekleme seçimlerin kaydedilir. FastFlag seçimleri panel kapanınca sıfırlanır. Değişiklikler bir sonraki başlatmada uygulanır.": "Worker and scaling choices are saved. FastFlags reset when the panel closes. Changes apply on the next launch.",
    "Kenar yumuşatma": "Anti-aliasing",
    "Oyun ayarı": "Game setting",
    "Kapalı": "Off",
    "Düşük değerler grafik yükünü azaltabilir. Yüksek değerler kenarları yumuşatır.": "Lower values can reduce graphics load. Higher values smooth edges.",
    "Çim ayrıntısı": "Grass detail",
    "Hareketsiz": "Still",
    "Çimleri gizle": "Hide grass",
    "Yalnızca arazi çimlerini etkiler. Haritadaki diğer bitkiler aynı kalabilir.": "Affects terrain grass only. Other plants on the map may stay the same.",
    "Doku iş parçacıkları": "Texture workers",
    "CPU ile çözülen ETC2 dokuları için üst sınır. 1, tek iş parçacığı kullanır. Güncel Ayaz Player gerekir.": "Total worker threads including the caller. CPU ETC2 only; requires the new Ayaz build.",
    "Gamescope ön ayarı": "Gamescope preset",
    "Yerel (kapalı)": "Native (off)",
    "1080p çıkış, arayüz dahil, tam ekran. Gamescope gerekir; deneysel.": "1080p output, includes UI, full screen. Requires gamescope; experimental.",
    "Doku kalitesi": "Texture quality",
    "Profil varsayılanı": "Profile default",
    "Önce doku kalitesi": "Prioritize texture quality",
    "Önce FPS / bellek": "Prioritize FPS / memory",
    "Kalite modu BC sıkıştırmayı yalnızca VRAM düşükken kullanır. FPS/bellek modu BC sıkıştırmayı tercih eder; doku kalitesi azalabilir.": "Quality mode uses BC compression only when VRAM is low. FPS/memory mode prefers BC compression; texture quality may be reduced.",
    "Düşük çözünürlük daha az piksel işler fakat arayüz dahil keskinliği azaltabilir. 540p, 1080p piksel sayısının dörtte biridir.": "Lower resolution renders fewer pixels but can reduce sharpness, including UI. 540p uses one quarter of the pixels of 1080p.",
    "Maksimum FPS profilinde panel FastFlag’leri uygulanmaz.": "Panel FastFlags are not applied in the Maximum FPS profile.",
    "Varsayılana dön": "Reset to default",
    "Profili dışa aktar": "Export profile",
    "Profili içe aktar": "Import profile",
    "Başlatıcıya dön": "Back to launcher",
    "Roblox’un izin listesi değişebilir. Android istemcisi bazı ayarları yok sayabilir. Bu seçenekler ping ayarı değildir.": "Roblox’s allowlist may change. The Android client may ignore some settings. These options do not affect ping.",
    "Ayaz hakkında  ↗": "About Ayaz  ↗",
    "ayaz-profil.json": "ayaz-profile.json",
    "Ayaz profili (*.json)": "Ayaz profile (*.json)",
    "Profil kaydedilemedi.\n{error}": "Could not save the profile.\n{error}",
    "Profil yüklenemedi.\n{error}": "Could not load the profile.\n{error}",
    "Bu dosya bir Ayaz profili değil.": "This file is not an Ayaz profile.",
    "Profil veya FPS değeri tanınmıyor.": "Unknown profile or FPS value.",
    "FastFlag değeri tanınmıyor.": "Unknown FastFlag value.",
    "Ana makine ayarı tanınmıyor.": "Unknown host setting.",
    "Gamescope bulunamadı. Ön ayarı kapatıp tekrar dene.": "Gamescope was not found. Turn off the preset and try again.",
    "Nightcap {base} tabanlı bağımsız Linux başlatıcısı. Nightcap projesi, "
    "CoderDayton veya Roblox ile resmî bağlantısı yoktur ve onlar tarafından onaylanmamıştır."
    "\n\nApache License 2.0\nCopyright 2026 komaruworld\n"
    "Copyright 2026 CoderDayton and Nightcap contributors\n\n"
    "Ayaz: https://github.com/Orvii/ayaz\n"
    "Kaynak proje: https://github.com/CoderDayton/nightcap\n"
    "Lisans: ~/.local/share/ayaz/LICENSE": "Independent Linux launcher based on Nightcap {base}. It is not officially "
    "affiliated with or endorsed by the Nightcap project, CoderDayton or Roblox."
    "\n\nApache License 2.0\nCopyright 2026 komaruworld\n"
    "Copyright 2026 CoderDayton and Nightcap contributors\n\n"
    "Ayaz: https://github.com/Orvii/ayaz\n"
    "Upstream project: https://github.com/CoderDayton/nightcap\n"
    "License: ~/.local/share/ayaz/LICENSE",
    # Account and setup page
    "Roblox hesabı": "Roblox account",
    "İlk girişte Roblox penceresinde QR kodunu veya parolanı kullan. Kayıtlı oturumun varsa doğrudan devam edersin.": "On first sign-in, use the QR code or your password in the Roblox window. With a saved session you continue directly.",
    "Giriş yap veya devam et": "Sign in or continue",
    "Oyuncu ayarları  ↗": "Player settings  ↗",
    "Oyuncu ayarları açılamadı.": "Could not open player settings.",
    "Kurulum ve güncelleme": "Install and update",
    "Yenile": "Refresh",
    "Yerel paket  •  Tüm Ayaz profilleri": "Local package  •  All Ayaz profiles",
    "Uyumluluk paketi": "Compatibility package",
    "Orijinal Nightcap kararlı sürümü  •  İsteğe bağlı": "Original Nightcap stable release  •  Optional",
    "Kurulu": "Installed",
    "Kurulu değil": "Not installed",
    "Kur": "Install",
    "Güncelle": "Update",
    "Nightcap verilerini aktar": "Import Nightcap data",
    "Ayarları ve kurulu Roblox istemcisini kopyalar. Oturum bilgileri kopyalanmaz.": "Copies settings and the installed Roblox client. Sign-in data is not copied.",
    "Aktar": "Import",
    "Nightcap ayarları ve kurulu Roblox istemcisi Ayaz’a kopyalanacak. "
    "Ayaz’da zaten olan dosyalar değiştirilmez, oturum bilgileri kopyalanmaz. "
    "Devam edilsin mi?": "Nightcap settings and the installed Roblox client will be copied to Ayaz. "
    "Files Ayaz already has are not changed, and sign-in data is not copied. "
    "Continue?",
    "Veriler kopyalanıyor…": "Copying data…",
    "Nightcap verileri aktarıldı. İlk açılışta Roblox’a yeniden giriş yapman gerekebilir.": "Nightcap data imported. You may need to sign in to Roblox again on first launch.",
    "Aktarım başarısız. ": "Import failed. ",
    "Kurulumlar kontrol ediliyor…": "Checking installations…",
    "Flatpak bilgileri alınamadı. Flatpak kurulumunu kontrol et.": "Could not read Flatpak information. Check your Flatpak installation.",
    "Kurulum ve güncelleme için önce oyunu kapat.": "Close the game before installing or updating.",
    "Ayaz ve Nightcap ayarlarını ve oturumlarını ayrı tutar.": "Ayaz and Nightcap keep their settings and sessions separate.",
    "Yerel Ayaz paketi eksik veya SHA256SUMS ile doğrulanamadı.": "The local Ayaz package is missing or failed the SHA256SUMS check.",
    "Flatpak işlemi sürüyor. Lütfen Ayaz’ı açık tut.": "Flatpak operation in progress. Please keep Ayaz open.",
    "Flatpak işlemi tamamlandı.": "Flatpak operation complete.",
    "İşlem başarısız. ": "Operation failed. ",
    "Flatpak kullanılamıyor.": "Flatpak is not available.",
    "Nightcap {tag} yayınlandı. Ayaz şu an Nightcap {base} tabanlı.": "Nightcap {tag} is out. Ayaz is currently based on Nightcap {base}.",
    "Dil": "Language",
    "Dil değişikliği panel yeniden başlatıldığında uygulanır.": "The language change applies after restarting the panel.",
}


def t(text):
    return EN.get(text, text) if LANG == "en" else text


def upper(text):
    return (text.replace("i", "İ") if LANG == "tr" else text).upper()


def bundle_ok(bundle=BUNDLE, sums=SUMS):
    """The bundle must match the checksum shipped next to it."""
    try:
        expected = {
            name.lstrip("*"): digest.lower()
            for digest, name in (
                line.split(maxsplit=1)
                for line in sums.read_text().splitlines()
                if line.strip()
            )
        }.get(bundle.name)
        with bundle.open("rb") as f:
            return (
                expected is not None
                and hashlib.file_digest(f, "sha256").hexdigest() == expected
            )
    except (OSError, ValueError):
        return False


def newer(tag, base=BASE_VERSION):
    """True when a release tag such as v0.6.2 is newer than the base version."""
    try:
        parse = lambda v: tuple(int(x) for x in v.lstrip("v").split("-")[0].split("."))  # noqa: E731
        return parse(tag) > parse(base)
    except ValueError:
        return False


def read_history(path=HISTORY, limit=50):
    try:
        lines = path.read_text().splitlines()
    except OSError:
        return []
    out = []
    for line in lines[-limit:]:
        try:
            out.append(json.loads(line))
        except ValueError:
            continue
    return out


def add_history(entry, path=HISTORY):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a") as f:
        f.write(json.dumps(entry, ensure_ascii=False) + "\n")


def number(n, d=1):
    text = f"{n:.{d}f}"
    return text.replace(".", ",") if LANG == "tr" else text


def saved_profile(value):
    """Index of a stored profile: its key, or the Turkish name older versions saved."""
    for i, (name, key, *_) in enumerate(profiles):
        if value in (key, name):
            return i
    return 0


def clock(s):
    return f"{int(s) // 60}:{int(s) % 60:02}"


def layout(parent=None, h=False, space=10, margin=0):
    box = (QHBoxLayout if h else QVBoxLayout)(parent)
    box.setContentsMargins(margin, margin, margin, margin)
    box.setSpacing(space)
    return box


def label(text, size=14, color="#f3f5ff", weight=500):
    w = QLabel(text)
    w.setTextFormat(Qt.TextFormat.PlainText)
    w.setStyleSheet(
        f"background:transparent;color:{color};font-size:{size}px;font-weight:{weight};border:none;"
    )
    return w


def button(text, fn, kind=""):
    b = QPushButton(text)
    b.setObjectName(kind)
    b.setCursor(Qt.CursorShape.PointingHandCursor)
    b.clicked.connect(fn)
    return b


def card():
    w = QFrame()
    w.setObjectName("card")
    return w


def art(name):
    path = Path(BIN).resolve().parent.parent / "share" / "ayaz" / name
    if "__file__" in globals():
        path = Path(__file__).parent / "art" / name
    return QPixmap(str(path))


def logo():
    return art("fox.png")


class Selector(QComboBox):
    def paintEvent(self, event):
        super().paintEvent(event)
        p = QPainter(self)
        p.setRenderHint(AA)
        p.setPen(QPen(C("#d2d8f0" if self.isEnabled() else "#757e99"), 1.8))
        x = self.width() - 22
        y = self.height() / 2
        p.drawPolyline(
            QPolygonF([QPointF(x - 5, y - 2), QPointF(x, y + 3), QPointF(x + 5, y - 2)])
        )


class Landscape(QFrame):
    image = None

    def paintEvent(self, event):
        if self.image is None or self.image.size() != self.size():
            self.image = QPixmap(self.size())
            self.image.fill(Qt.GlobalColor.transparent)
            p = QPainter(self.image)
            p.setRenderHint(AA)
            w, h = self.width(), self.height()
            clip = QPainterPath()
            clip.addRoundedRect(QRectF(0, 0, w, h), 20, 20)
            p.setClipPath(clip)
            if not hasattr(self, "scene"):
                Landscape.scene = art("aurora.png")
            p.fillRect(self.rect(), C("#112039"))
            if not self.scene.isNull():
                p.setRenderHint(QPainter.RenderHint.SmoothPixmapTransform)
                sw, sh = self.scene.width(), self.scene.height()
                scale = max(w / sw, h / sh)
                source = QRectF(
                    (sw - w / scale) / 2, (sh - h / scale) * 0.33, w / scale, h / scale
                )
                p.drawPixmap(QRectF(self.rect()), self.scene, source)
            shade = QLinearGradient(0, 0, w * 0.58, 0)
            shade.setColorAt(0, C("#b8081020"))
            shade.setColorAt(0.48, C("#78081020"))
            shade.setColorAt(1, C("#00081020"))
            p.fillRect(self.rect(), shade)
            if self.objectName() == "section":
                p.fillRect(self.rect(), C("#bf11192e"))
            p.end()
        QPainter(self).drawPixmap(0, 0, self.image)


class Chart(QWidget):
    points = []
    seconds = 0

    def __init__(self):
        super().__init__()
        self.setMinimumHeight(114)
        self.setMouseTracking(True)

    def mouseMoveEvent(self, e):
        if self.points:
            i = max(
                0,
                min(
                    len(self.points) - 1,
                    int(
                        (e.position().x() - 33)
                        / max(1, self.width() - 41)
                        * len(self.points)
                    ),
                ),
            )
            QToolTip.showText(
                e.globalPosition().toPoint(),
                f"{clock(self.seconds * i / len(self.points))}   •   {number(self.points[i])} FPS",
                self,
            )

    def paintEvent(self, e):
        p = QPainter(self)
        p.setRenderHint(AA)
        if not self.points:
            p.setPen(C(muted))
            p.drawText(
                self.rect(),
                center,
                t("Kare kaydı aldığında grafik burada görünecek."),
            )
            return
        w, h = self.width() - 43, self.height() - 31
        top = max(60, math.ceil(max(self.points) / 30) * 30)
        f = QFont("Inter")
        f.setPixelSize(11)
        p.setFont(f)
        for i in range(4):
            y = 7 + i * h / 3
            p.setPen(C("#303449"))
            p.drawLine(33, int(y), 33 + w, int(y))
            p.setPen(C(muted))
            p.drawText(0, int(y) + 4, str(round(top * (3 - i) / 3)))
        line = QPainterPath()
        for i, v in enumerate(self.points):
            pos = QPointF(
                33 + w * i / max(len(self.points) - 1, 1), 7 + h * (1 - v / top)
            )
            (line.lineTo if i else line.moveTo)(pos)
        fill = QPainterPath(line)
        fill.lineTo(w + 33, 7 + h)
        fill.lineTo(33, 7 + h)
        grad = QLinearGradient(0, 7, 0, h + 7)
        grad.setColorAt(0, C("#5579efd1"))
        grad.setColorAt(1, C("#0079efd1"))
        p.fillPath(fill, grad)
        p.setPen(QPen(C(mint), 1.9))
        p.drawPath(line)
        p.setPen(C(muted))
        for i in range(5):
            p.drawText(int(33 + (w - 25) * i / 4), h + 27, clock(i * self.seconds / 4))


class Panel(QWidget):
    def __init__(self):
        super().__init__()
        self.setWindowTitle(t("Ayaz • Performans"))
        self.setWindowIcon(QIcon(logo()))
        self.resize(1040, 735)
        self.setMinimumSize(930, 675)
        self.cfg = QSettings("Nightcap", "Performans")
        self.jobs = {}
        self.stamp = None
        self.running = False
        root = layout(self, space=18, margin=26)
        top = layout(h=True, space=12)
        root.addLayout(top)
        mark = QLabel()
        mark.setPixmap(
            logo().scaled(
                39,
                39,
                Qt.AspectRatioMode.KeepAspectRatio,
                Qt.TransformationMode.SmoothTransformation,
            )
        )
        top.addWidget(mark)
        top.addWidget(label("Ayaz", 23, weight=750))
        top.addSpacing(24)
        self.stack = QStackedWidget()
        self.tabs = []
        for i, txt in enumerate(
            ["Başlatıcı", "Ölçüm merkezi", "Grafik ve CPU", "Hesap ve kurulum"]
        ):
            b = button(t(txt), lambda _, i=i: self.tab(i), "tab")
            b.setCheckable(True)
            self.tabs.append(b)
            top.addWidget(b)
        top.addStretch()
        self.state = label(t("●   Hazır"), 13, mint)
        top.addWidget(self.state)
        root.addWidget(self.stack, 1)
        home = QWidget()
        self.stack.addWidget(home)
        body = layout(home, space=18)
        hero = Landscape()
        hero.setFixedHeight(217)
        body.addWidget(hero)
        info = layout(hero, space=3, margin=25)
        self.badge = label("", 12, mint, 700)
        info.addWidget(self.badge)
        self.title = label("", 42, weight=750)
        info.addWidget(self.title)
        self.desc = label("", 14, "#d3d7ef")
        self.desc.setWordWrap(True)
        info.addWidget(self.desc)
        info.addStretch()
        self.start = button(t("▶    Oyunu başlat"), self.launch, "start")
        self.start.setFixedSize(205, 47)
        info.addWidget(self.start)
        row = layout(h=True, space=18)
        body.addLayout(row, 1)
        left, right = card(), card()
        row.addWidget(left, 40)
        row.addWidget(right, 60)
        a = layout(left, space=9, margin=21)
        a.addWidget(label(t("Oyun ayarları"), 19, weight=700))
        a.addStretch()
        a.addWidget(label(t("Performans profili"), 13, muted))
        self.profile = Selector()
        self.profile.addItems([t(p[0]) for p in profiles])
        a.addWidget(self.profile)
        self.profile.setCurrentIndex(saved_profile(self.cfg.value("profile", "cap")))
        a.addStretch()
        self.budget = label("", 13, muted)
        a.addWidget(self.budget)
        self.fps = Selector()
        self.fps.addItems([f"{n} FPS" for n in targets])
        a.addWidget(self.fps)
        self.fps.setCurrentText(self.cfg.value("fps", "120 FPS"))
        a.addStretch()
        self.record = QCheckBox(t("Kare sürelerini kaydet"))
        self.record.setCursor(Qt.CursorShape.PointingHandCursor)
        a.addWidget(self.record)
        self.analysis = QCheckBox(t("Sunum iş parçacığını analiz et"))
        self.analysis.setCursor(Qt.CursorShape.PointingHandCursor)
        a.addWidget(self.analysis)
        self.analysis.toggled.connect(self.toggle_analysis)
        self.hint = label("", 12, muted)
        self.hint.setWordWrap(True)
        a.addWidget(self.hint)
        self.fps.currentIndexChanged.connect(self.refresh)
        self.profile.currentIndexChanged.connect(self.refresh)
        self.record.toggled.connect(self.refresh)
        r = layout(right, space=12, margin=21)
        line = layout(h=True)
        r.addLayout(line)
        line.addWidget(label(t("Son kayıt"), 19, weight=700))
        line.addStretch()
        self.when = label("", 12, muted)
        line.addWidget(self.when)
        stats = layout(h=True)
        r.addLayout(stats)
        self.stats = []
        for title in ["Ortalama FPS", "En düşük %1", "P99 kare süresi"]:
            col = layout(space=3)
            stats.addLayout(col, 1)
            col.addWidget(label(t(title), 12, muted))
            val = label("—", 23, weight=700)
            col.addWidget(val)
            self.stats.append(val)
        self.graph = Chart()
        r.addWidget(self.graph, 1)
        self.summary = label("", 12, muted)
        r.addWidget(self.summary)
        self.measure_page()
        self.flag_page()
        self.checked = False
        self.result = ""
        self.hub_page()
        self.tab(0)
        self.refresh()
        self.poll()
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.poll)
        self.timer.start(5000)

    def tab(self, i):
        self.stack.setCurrentIndex(i)
        for index, b in enumerate(self.tabs):
            b.setChecked(i == index)

    def toggle_analysis(self, checked):
        if checked:
            self.record.setChecked(True)
        self.refresh()

    def refresh(self):
        if hasattr(self, "login"):
            self.sync_hub()
        name, key, branch, description = profiles[self.profile.currentIndex()]
        fixed = key == "cap"
        fps = targets[self.fps.currentIndex()]
        self.fps.setEnabled(fixed)
        can = key != "fallback"
        self.analysis.setVisible(key == "max")
        if key != "max" or not self.record.isChecked():
            self.analysis.setChecked(False)
        self.record.setEnabled(can)
        if not can:
            self.record.setChecked(False)
        host = key != "fallback"
        self.workers.setEnabled(host)
        self.scale.setEnabled(host)
        self.texture.setEnabled(host)
        flags = key != "max"
        self.aa.setEnabled(flags)
        self.grass.setEnabled(flags)
        self.sync_flags()
        self.badge.setText(
            f"{upper(t(branch))}  /  {upper(t(name)) if not fixed else t('FPS HEDEFİ')}"
        )
        if self.flag_suffix():
            self.badge.setText(self.badge.text() + "   /   FASTFLAG")
        self.title.setText(f"{fps} FPS" if fixed else t(name))
        self.desc.setText(
            t("Hedef kare süresi  {ms} ms").format(ms=number(1000 / fps, 2))
            if fixed
            else t(description)
        )
        self.budget.setText(
            t("FPS hedefi")
            if fixed
            else t("FPS hedefi   ·   Sabit FPS profilinde etkin")
        )
        self.hint.setText(
            (
                t("Önceki kaydın üzerine yazar.")
                if self.record.isChecked()
                else t("Ölçüm için bu seçeneği aç.")
            )
            if can
            else t("Kayıt için Uyumluluk dışında bir profil seç.")
        )
        if self.analysis.isChecked():
            self.hint.setText(
                t("Ölçüm merkezinde 15 saniye ölç. Analiz FPS’i etkileyebilir.")
            )
        self.cfg.setValue("profile", key)
        self.cfg.setValue("fps", self.fps.currentText())
        self.cfg.setValue("workers", self.workers_value())
        self.cfg.setValue("scale", self.scale_value())
        self.cfg.setValue("texture", self.texture_value())

    def workers_value(self):
        return WORKERS[self.workers.currentIndex()]

    def scale_value(self):
        return SCALES[self.scale.currentIndex()]

    def texture_value(self):
        return TEXTURES[self.texture.currentIndex()]

    def host_suffix(self):
        if profiles[self.profile.currentIndex()][1] == "fallback":
            return ""
        workers, scale = self.workers_value(), self.scale_value()
        texture = self.texture_value()
        if workers == "auto" and scale == "native" and texture == "auto":
            return ""
        suffix = f"@{workers}:{scale}"
        return suffix if texture == "auto" else f"{suffix}:{texture}"

    def needs_gamescope(self):
        return (
            profiles[self.profile.currentIndex()][1] != "fallback"
            and self.scale_value() != "native"
        )

    def mode(self):
        return self.base_mode() + self.flag_suffix() + self.host_suffix()

    def base_mode(self):
        key = profiles[self.profile.currentIndex()][1]
        if key == "cap":
            return ("trace-" if self.record.isChecked() else "cap-") + str(
                targets[self.fps.currentIndex()]
            )
        if key == "max" and self.analysis.isChecked():
            return "max-analysis"
        if self.record.isChecked():
            return RECORD_MODES.get(key, key)
        return key

    def hub_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        body = layout(page, space=14)
        auth = Landscape()
        auth.setObjectName("section")
        body.addWidget(auth)
        a = layout(auth, space=12, margin=22)
        a.addWidget(label(t("Roblox hesabı"), 21, weight=700))
        info = label(
            t(
                "İlk girişte Roblox penceresinde QR kodunu veya parolanı kullan. Kayıtlı oturumun varsa doğrudan devam edersin."
            ),
            14,
            "#e1e8fc",
        )
        info.setWordWrap(True)
        a.addWidget(info)
        controls = layout(h=True)
        a.addLayout(controls)
        self.login = button(
            t("Giriş yap veya devam et"), lambda: self.launch(True), "start"
        )
        controls.addWidget(self.login)
        self.settings = button(t("Oyuncu ayarları  ↗"), self.open_settings)
        controls.addWidget(self.settings)
        controls.addStretch()
        self.selection = label("", 13, mint)
        controls.addWidget(self.selection)
        self.packages = {}
        self.known = False
        self.pending = False
        self.busy = False
        self.actions = {}
        self.versions = {}
        box = card()
        body.addWidget(box)
        area = layout(box, space=15, margin=22)
        header = layout(h=True)
        area.addLayout(header)
        header.addWidget(label(t("Kurulum ve güncelleme"), 19, weight=700))
        header.addStretch()
        self.reload = button(t("Yenile"), self.refresh_inventory, "tab")
        header.addWidget(self.reload)
        for key, title, desc in [
            ("ayaz", "Ayaz Player", "Yerel paket  •  Tüm Ayaz profilleri"),
            (
                "stable",
                "Uyumluluk paketi",
                "Orijinal Nightcap kararlı sürümü  •  İsteğe bağlı",
            ),
        ]:
            row = layout(h=True, space=14)
            area.addLayout(row)
            col = layout(space=4)
            row.addLayout(col, 1)
            col.addWidget(label(t(title), 16, weight=650))
            col.addWidget(label(t(desc), 13, muted))
            self.versions[key] = label("", 13, mint)
            row.addWidget(self.versions[key])
            self.actions[key] = button("", lambda _, k=key: self.manage(k))
            self.actions[key].setMinimumWidth(150)
            row.addWidget(self.actions[key])
        move = layout(h=True, space=14)
        area.addLayout(move)
        col = layout(space=4)
        move.addLayout(col, 1)
        col.addWidget(label(t("Nightcap verilerini aktar"), 16, weight=650))
        col.addWidget(
            label(
                t(
                    "Ayarları ve kurulu Roblox istemcisini kopyalar. Oturum bilgileri kopyalanmaz."
                ),
                13,
                muted,
            )
        )
        self.migrate = button(t("Aktar"), self.migrate_data)
        self.migrate.setMinimumWidth(150)
        move.addWidget(self.migrate)
        self.upstream = label("", 13, mint)
        self.upstream.setWordWrap(True)
        area.addWidget(self.upstream)
        self.notice = label(t("Kurulumlar kontrol ediliyor…"), 13, muted)
        self.notice.setWordWrap(True)
        body.addWidget(self.notice)
        body.addStretch()
        bottom = layout(h=True, space=10)
        body.addLayout(bottom)
        bottom.addWidget(button(t("Başlatıcıya dön"), lambda: self.tab(0), "tab"))
        bottom.addStretch()
        bottom.addWidget(label(t("Dil"), 13, muted))
        self.lang = Selector()
        self.lang.addItems(["Türkçe", "English"])
        self.lang.setCurrentIndex(LANGS.index(LANG))
        self.lang.currentIndexChanged.connect(self.lang_changed)
        bottom.addWidget(self.lang)
        self.inventory()
        self.check_upstream()

    def lang_changed(self, index):
        lang = LANGS[index]
        self.cfg.setValue("lang", lang)
        text = "Dil değişikliği panel yeniden başlatıldığında uygulanır."
        self.result = EN[text] if lang == "en" else text
        self.sync_hub()

    def branch(self):
        return (
            "stable"
            if profiles[self.profile.currentIndex()][1] == "fallback"
            else "ayaz"
        )

    def refresh_inventory(self):
        self.result = ""
        self.inventory()

    def inventory(self):
        if self.busy:
            return
        self.run(
            "inventory",
            self.listed,
            ["list", "--user", "--app", "--columns=application,branch,version"],
        )

    def listed(self, text, code):
        self.packages = {}
        legacy = None
        self.known = not code
        for line in text.splitlines():
            fields = line.split()
            if len(fields) < 2:
                continue
            version = fields[2] if len(fields) > 2 else t("Kurulu")
            if fields[0] == APP:
                self.packages["ayaz"] = version
            elif fields[0] == UPSTREAM and fields[1] == "stable":
                self.packages["stable"] = version
            elif fields[0] == UPSTREAM and fields[1] == "ayaz":
                legacy = version
        global LEGACY
        was = LEGACY
        LEGACY = "ayaz" not in self.packages and legacy is not None
        if LEGACY:
            self.packages["ayaz"] = legacy + t(" (eski kurulum)")
        if was != LEGACY:
            self.stamp = None
        if code:
            self.result = t(
                "Flatpak bilgileri alınamadı. Flatpak kurulumunu kontrol et."
            )
        self.sync_hub()

    def sync_hub(self):
        if not self.busy:
            tip = (
                t("Kurulum ve güncelleme için önce oyunu kapat.")
                if self.running
                else t("Ayaz ve Nightcap ayarlarını ve oturumlarını ayrı tutar.")
            )
            self.notice.setText(self.result or tip)
        ready = (
            self.known
            and not self.busy
            and not self.pending
            and not self.running
            and not self.active
            and self.checked
        )
        current = self.branch()
        installed = current in self.packages
        self.selection.setText(t(profiles[self.profile.currentIndex()][0]))
        self.login.setEnabled(ready and installed)
        self.settings.setEnabled(
            self.known
            and bool({"ayaz", "stable"} & self.packages.keys())
            and not self.busy
            and not self.pending
        )
        self.reload.setEnabled(not self.busy)
        self.start.setEnabled(ready)
        self.start.setText(
            t("Oyun açık")
            if self.running
            else t("Başlatılıyor…")
            if self.pending
            else t("Kurulumu aç")
            if self.known and not installed
            else t("▶    Oyunu başlat")
        )
        for key, b in self.actions.items():
            exists = key in self.packages
            self.versions[key].setText(
                self.packages.get(key, t("Kurulu değil")) if self.known else "—"
            )
            b.setText(t("Kur") if not exists else t("Güncelle"))
            b.setEnabled(ready and (key == "stable" or BUNDLE.exists() or not exists))
        self.migrate.setVisible(OLD_DATA.is_dir() and not LEGACY)
        self.migrate.setEnabled(
            ready and "ayaz" in self.packages and "migrate" not in self.jobs
        )

    def open_settings(self):
        args = (
            ["run", "--user", "--branch=ayaz", UPSTREAM, "--settings"]
            if LEGACY
            else ["run", "--user", APP, "--settings"]
            if "ayaz" in self.packages
            else ["run", "--user", "--branch=stable", UPSTREAM, "--settings"]
        )
        ok, _ = QProcess.startDetached("flatpak", args)
        if not ok:
            self.notice.setText(t("Oyuncu ayarları açılamadı."))

    def manage(self, key):
        if not self.actions[key].isEnabled():
            return
        if key == "ayaz":
            if not bundle_ok():
                self.notice.setText(
                    t("Yerel Ayaz paketi eksik veya SHA256SUMS ile doğrulanamadı.")
                )
                return
            args = ["install", "--reinstall", "--bundle", str(BUNDLE)]
        elif "stable" in self.packages:
            args = ["update", UPSTREAM + "//stable"]
        else:
            args = [
                "install",
                "--from",
                "https://coderdayton.github.io/nightcap/nightcap.flatpakref",
            ]
        self.busy = True
        self.sync_hub()
        self.notice.setText(t("Flatpak işlemi sürüyor. Lütfen Ayaz’ı açık tut."))
        self.run(
            "package",
            self.completed,
            [args[0], "--user", "--noninteractive", "-y", *args[1:]],
        )

    def migrate_data(self):
        if not self.migrate.isEnabled():
            return
        if (
            QMessageBox.question(
                self,
                t("Nightcap verilerini aktar"),
                t(
                    "Nightcap ayarları ve kurulu Roblox istemcisi Ayaz’a kopyalanacak. "
                    "Ayaz’da zaten olan dosyalar değiştirilmez, oturum bilgileri kopyalanmaz. "
                    "Devam edilsin mi?"
                ),
                QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                QMessageBox.StandardButton.No,
            )
            != QMessageBox.StandardButton.Yes
        ):
            return
        self.notice.setText(t("Veriler kopyalanıyor…"))
        self.run(
            "migrate",
            self.migrated,
            program=("/bin/sh", ["-c", MIGRATE, "sh", str(OLD_DATA), str(DATA)]),
        )
        self.sync_hub()

    def migrated(self, text, code):
        self.result = (
            t(
                "Nightcap verileri aktarıldı. İlk açılışta Roblox’a yeniden giriş yapman gerekebilir."
            )
            if code == 0
            else t("Aktarım başarısız. ") + text[-220:]
        )
        self.sync_hub()

    def check_upstream(self):
        if os.environ.get("AYAZ_NO_UPDATE_CHECK"):
            return
        last = float(self.cfg.value("upstream_checked", 0) or 0)
        cached = self.cfg.value("upstream_tag", "")
        if time.time() - last < 86400:
            self.show_upstream(cached)
            return
        self.run(
            "upstream",
            self.upstream_checked,
            program=("curl", ["-fsSL", "--max-time", "10", RELEASES]),
        )

    def upstream_checked(self, text, code):
        if code:
            return
        try:
            tag = json.loads(text).get("tag_name", "")
        except ValueError:
            return
        self.cfg.setValue("upstream_checked", time.time())
        self.cfg.setValue("upstream_tag", tag)
        self.show_upstream(tag)

    def show_upstream(self, tag):
        self.upstream.setText(
            t("Nightcap {tag} yayınlandı. Ayaz şu an Nightcap {base} tabanlı.").format(
                tag=tag.lstrip("v"), base=BASE_VERSION
            )
            if tag and newer(tag)
            else ""
        )

    def completed(self, text, code):
        self.busy = False
        self.known = False
        self.result = (
            t("Flatpak işlemi tamamlandı.")
            if code == 0
            else t("İşlem başarısız. ") + (text[-220:] or t("Flatpak kullanılamıyor."))
        )
        self.sync_hub()
        self.inventory()

    def released(self):
        self.pending = False
        self.poll()

    def launch(self, login=False):
        if self.branch() not in self.packages:
            self.tab(3)
            self.inventory()
            return
        if self.pending or self.busy or self.running:
            return
        if self.active:
            self.tab(1)
            return
        if self.needs_gamescope() and not shutil.which("gamescope"):
            return QMessageBox.warning(
                self,
                "Ayaz",
                t("Gamescope bulunamadı. Ön ayarı kapatıp tekrar dene."),
            )
        if self.record.isChecked() and trace_file().exists():
            if (
                QMessageBox.question(
                    self,
                    t("Yeni kayıt"),
                    t("Son kayıt değiştirilecek. Devam edilsin mi?"),
                    QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                    QMessageBox.StandardButton.No,
                )
                != QMessageBox.StandardButton.Yes
            ):
                return
        info = self.launch_info()
        mode = ("login-" if login else "") + self.mode()
        if info["record"]:
            info["trace_id"] = secrets.token_hex(16)
            mode += "#" + info["trace_id"]
        started = QProcess.startDetached(BIN, [mode])
        if not (started[0] if isinstance(started, tuple) else started):
            return QMessageBox.warning(self, "Ayaz", t("Başlatıcı çalıştırılamadı."))
        self.cfg.setValue("last_launch", json.dumps(info, ensure_ascii=False))
        self.pending = True
        self.sync_hub()
        self.state.setText(t("●   Başlatılıyor"))
        QTimer.singleShot(5000, self.released)

    def run(self, mode, callback, flatpak=None, program=None):
        if mode in self.jobs:
            return
        p = QProcess(self)
        self.jobs[mode] = p

        def finish(code, *_):
            if self.jobs.pop(mode, None) is None:
                return
            text = (
                bytes(
                    p.readAllStandardOutput() if code == 0 else p.readAllStandardError()
                )
                .decode(errors="replace")
                .strip()
            )
            callback(text, code)
            p.deleteLater()

        p.finished.connect(finish)
        p.errorOccurred.connect(
            lambda err: (
                finish(-1) if err == QProcess.ProcessError.FailedToStart else None
            )
        )
        if program:
            p.start(*program)
        elif flatpak:
            p.start("flatpak", flatpak)
        else:
            p.start(BIN, [mode])

    def poll(self):
        if self.isMinimized():
            return
        self.run("status", self.status)

    def load_finished_trace(self):
        try:
            stat = trace_file().stat()
        except OSError:
            self.stamp = None
            self.chart("", 1)
            return
        # Do not reparse the entire growing trace or log partial sessions while playing.
        if self.running or self.pending:
            return
        if stat.st_mtime_ns != self.stamp and "dashboard" not in self.jobs:
            self.stamp = stat.st_mtime_ns
            self.run("dashboard", self.chart)

    def status(self, text, code):
        self.running = text == "true"
        self.checked = not code
        if self.checked:
            self.load_finished_trace()
        self.sync_hub()
        self.state.setText(
            t("●   Durum alınamadı")
            if code
            else t("●   Oyun açık")
            if self.running
            else t("●   Hazır")
        )

    def chart(self, text, code):
        if code:
            self.graph.points = []
            self.when.clear()
            self.summary.setText(t("Henüz geçerli bir kayıt yok."))
            for w in self.stats:
                w.setText("—")
        else:
            fps, low, p99, jitter, seconds, n, *points = map(float, text.split())
            if self.stamp is None:
                return
            self.when.setText(
                datetime.fromtimestamp(self.stamp / 1e9).strftime(
                    t("%d.%m.%Y") + "  ·  %H:%M"
                )
            )
            for w, s in zip(
                self.stats,
                [number(fps), number(low) if low >= 0 else "—", number(p99, 2) + " ms"],
                strict=True,
            ):
                w.setText(s)
            self.summary.setText(
                t("{n} kare aralığı   •   P99 − medyan  {jitter} ms").format(
                    n=int(n), jitter=number(jitter, 2)
                )
            )
            self.graph.points = points
            self.graph.seconds = seconds
            if str(self.stamp) != self.cfg.value("history_stamp", ""):
                self.cfg.setValue("history_stamp", str(self.stamp))
                launch = self.recorded_launch(self.stamp)
                add_history(
                    {
                        "kind": "frames",
                        "time": self.stamp / 1e9,
                        "profile": launch.get("profile_name", ""),
                        "launch": launch,
                        "fps": fps,
                        "low": low,
                        "p99": p99,
                        "seconds": seconds,
                    }
                )
                self.load_history()
        self.graph.update()

    def raw_flag_suffix(self):
        aa = ["auto", "0", "2", "4"][self.aa.currentIndex()]
        grass = ["auto", "still", "off"][self.grass.currentIndex()]
        return "" if aa == grass == "auto" else f"+{aa}:{grass}"

    def flag_suffix(self):
        if profiles[self.profile.currentIndex()][1] == "max":
            return ""
        return self.raw_flag_suffix()

    def sync_flags(self):
        key = profiles[self.profile.currentIndex()][1]
        active = bool(self.flag_suffix())
        self.tabs[2].setText(t("Grafik ve CPU") + ("  •" if active else ""))
        if active:
            state = t("Sonraki başlatmada uygulanacak")
        elif key == "max" and self.raw_flag_suffix():
            state = t("Maksimum FPS profilinde panel FastFlag’leri uygulanmaz.")
        else:
            state = t("Ek ayar yok")
        self.flag_state.setText(state)
        self.flag_reset.setEnabled(active or bool(self.host_suffix()))

    def flag_changed(self):
        self.refresh()

    def reset_flags(self):
        if self.aa.isEnabled():
            self.aa.setCurrentIndex(0)
            self.grass.setCurrentIndex(0)
        if self.workers.isEnabled():
            self.workers.setCurrentIndex(0)
            self.scale.setCurrentIndex(0)
            self.texture.setCurrentIndex(0)

    def flag_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        shell = layout(page)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.Shape.NoFrame)
        scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        content = QWidget()
        scroll.setWidget(content)
        shell.addWidget(scroll)
        root = layout(content, space=10)
        root.setContentsMargins(0, 0, 10, 0)
        head = Landscape()
        head.setObjectName("section")
        root.addWidget(head)
        col = layout(head, space=12, margin=22)
        title = layout(h=True)
        col.addLayout(title)
        title.addWidget(label(t("Grafik seçenekleri"), 20, weight=700))
        title.addStretch()
        self.flag_state = label(t("Ek ayar yok"), 13, mint)
        title.addWidget(self.flag_state)
        explanation = label(
            t(
                "Doku ve ölçekleme seçimlerin kaydedilir. FastFlag seçimleri panel kapanınca sıfırlanır. Değişiklikler bir sonraki başlatmada uygulanır."
            ),
            14,
            "#e1e8fc",
        )
        explanation.setWordWrap(True)
        col.addWidget(explanation)
        row = layout(h=True, space=16)
        root.addLayout(row)
        self.aa = Selector()
        self.grass = Selector()
        for widget, title, items, helptext in [
            (
                self.aa,
                "Kenar yumuşatma",
                ["Oyun ayarı", "Kapalı", "2× MSAA", "4× MSAA"],
                "Düşük değerler grafik yükünü azaltabilir. Yüksek değerler kenarları yumuşatır.",
            ),
            (
                self.grass,
                "Çim ayrıntısı",
                ["Oyun ayarı", "Hareketsiz", "Çimleri gizle"],
                "Yalnızca arazi çimlerini etkiler. Haritadaki diğer bitkiler aynı kalabilir.",
            ),
        ]:
            box = card()
            row.addWidget(box, 1)
            c = layout(box, space=10, margin=16)
            c.addWidget(label(t(title), 17, weight=650))
            widget.addItems([t(item) for item in items])
            c.addWidget(widget)
            hint = label(t(helptext), 13, muted)
            hint.setWordWrap(True)
            c.addWidget(hint)
            widget.currentIndexChanged.connect(self.flag_changed)
        host = layout(h=True, space=16)
        root.addLayout(host)
        self.workers = Selector()
        self.scale = Selector()
        self.texture = Selector()
        saved_workers = self.cfg.value("workers", "auto")
        saved_scale = self.cfg.value("scale", "native")
        saved_texture = self.cfg.value("texture", "auto")
        for widget, title, items, helptext, values, current in [
            (
                self.workers,
                "Doku iş parçacıkları",
                WORKER_NAMES,
                "CPU ile çözülen ETC2 dokuları için üst sınır. 1, tek iş parçacığı kullanır. Güncel Ayaz Player gerekir.",
                WORKERS,
                saved_workers,
            ),
            (
                self.scale,
                "Gamescope ön ayarı",
                SCALE_NAMES,
                "1080p çıkış, arayüz dahil, tam ekran. Gamescope gerekir; deneysel.",
                SCALES,
                saved_scale,
            ),
        ]:
            box = card()
            host.addWidget(box, 1)
            c = layout(box, space=10, margin=16)
            c.addWidget(label(t(title), 17, weight=650))
            widget.addItems([t(item) for item in items])
            widget.setCurrentIndex(values.index(current) if current in values else 0)
            c.addWidget(widget)
            hint = label(t(helptext), 13, muted)
            hint.setWordWrap(True)
            c.addWidget(hint)
            if widget is self.scale:
                quality_hint = label(
                    t(
                        "Düşük çözünürlük daha az piksel işler fakat arayüz dahil keskinliği azaltabilir. 540p, 1080p piksel sayısının dörtte biridir."
                    ),
                    13,
                    muted,
                )
                quality_hint.setWordWrap(True)
                c.addWidget(quality_hint)
            widget.currentIndexChanged.connect(self.refresh)
        texture_box = card()
        root.addWidget(texture_box)
        texture_layout = layout(texture_box, space=10, margin=16)
        texture_layout.addWidget(label(t("Doku kalitesi"), 17, weight=650))
        self.texture.addItems([t(item) for item in TEXTURE_NAMES])
        self.texture.setCurrentIndex(
            TEXTURES.index(saved_texture) if saved_texture in TEXTURES else 0
        )
        texture_layout.addWidget(self.texture)
        hint = label(
            t(
                "Kalite modu BC sıkıştırmayı yalnızca VRAM düşükken kullanır. FPS/bellek modu BC sıkıştırmayı tercih eder; doku kalitesi azalabilir."
            ),
            13,
            muted,
        )
        hint.setWordWrap(True)
        texture_layout.addWidget(hint)
        self.texture.currentIndexChanged.connect(self.refresh)
        actions = layout(h=True)
        root.addLayout(actions)
        self.flag_reset = button(t("Varsayılana dön"), self.reset_flags)
        self.flag_reset.setEnabled(False)
        actions.addWidget(self.flag_reset)
        actions.addWidget(button(t("Profili dışa aktar"), self.export_profile))
        actions.addWidget(button(t("Profili içe aktar"), self.import_profile))
        actions.addStretch()
        actions.addWidget(button(t("Başlatıcıya dön"), lambda: self.tab(0), "start"))
        root.addStretch()
        foot = label(
            t(
                "Roblox’un izin listesi değişebilir. Android istemcisi bazı ayarları yok sayabilir. Bu seçenekler ping ayarı değildir."
            ),
            13,
            muted,
        )
        foot.setWordWrap(True)
        root.addWidget(foot)
        about = button(t("Ayaz hakkında  ↗"), self.about, "tab")
        root.addWidget(about)

    def launch_info(self):
        name, key, _, _ = profiles[self.profile.currentIndex()]
        flags_off = key == "max"
        host_off = key == "fallback"
        return {
            "profile": key,
            "profile_name": name + (" · V3" if self.analysis.isChecked() else ""),
            "analysis": self.analysis.isChecked(),
            "fps_target": targets[self.fps.currentIndex()] if key == "cap" else None,
            "record": self.record.isChecked(),
            "antialiasing": "auto"
            if flags_off
            else ["auto", "0", "2", "4"][self.aa.currentIndex()],
            "grass": "auto"
            if flags_off
            else ["auto", "still", "off"][self.grass.currentIndex()],
            "workers": "auto" if host_off else self.workers_value(),
            "scale": "native" if host_off else self.scale_value(),
            "texture": "auto" if host_off else self.texture_value(),
            "package": "stable"
            if key == "fallback"
            else ("legacy" if LEGACY else "ayaz"),
        }

    def last_launch(self):
        try:
            launch = json.loads(self.cfg.value("last_launch", "") or "{}")
            return launch if isinstance(launch, dict) else {}
        except (TypeError, ValueError):
            return {}

    def recorded_launch(self, stamp=None):
        # A detached launcher can fail before the player ever opens its trace.
        launch = self.last_launch()
        trace_id = launch.get("trace_id")
        if not launch.get("record") or not trace_id:
            return {}
        try:
            with trace_file().open("rb") as stream:
                if stamp is not None and os.fstat(stream.fileno()).st_mtime_ns != stamp:
                    return {}
                if stream.readline(8).strip() != b"[":
                    return {}
                event = json.loads(stream.readline(512).rstrip(b",\r\n"))
        except (OSError, ValueError):
            return {}
        if not isinstance(event, dict) or event.get("name") != f"ayaz:{trace_id}":
            return {}
        return launch

    def profile_data(self):
        return {
            "ayaz_profile": 1,
            "analysis": self.analysis.isChecked(),
            "profile": profiles[self.profile.currentIndex()][1],
            "fps": targets[self.fps.currentIndex()],
            "record": self.record.isChecked(),
            "antialiasing": ["auto", "0", "2", "4"][self.aa.currentIndex()],
            "grass": ["auto", "still", "off"][self.grass.currentIndex()],
            "workers": self.workers_value(),
            "scale": self.scale_value(),
            "texture": self.texture_value(),
        }

    def apply_profile(self, data):
        if not isinstance(data, dict) or data.get("ayaz_profile") != 1:
            raise ValueError(t("Bu dosya bir Ayaz profili değil."))
        keys = [p[1] for p in profiles]
        if data.get("profile") not in keys or data.get("fps") not in targets:
            raise ValueError(t("Profil veya FPS değeri tanınmıyor."))
        aa = ["auto", "0", "2", "4"]
        grass = ["auto", "still", "off"]
        workers = data.get("workers", data.get("texture_workers", "auto"))
        scale = data.get("scale", data.get("gamescope", "native"))
        texture = data.get("texture", "auto")
        if (
            data.get("antialiasing", "auto") not in aa
            or data.get("grass", "auto") not in grass
        ):
            raise ValueError(t("FastFlag değeri tanınmıyor."))
        if workers not in WORKERS or scale not in SCALES or texture not in TEXTURES:
            raise ValueError(t("Ana makine ayarı tanınmıyor."))
        self.analysis.setChecked(False)
        self.profile.setCurrentIndex(keys.index(data["profile"]))
        self.fps.setCurrentIndex(targets.index(data["fps"]))
        self.aa.setCurrentIndex(aa.index(data.get("antialiasing", "auto")))
        self.grass.setCurrentIndex(grass.index(data.get("grass", "auto")))
        self.workers.setCurrentIndex(WORKERS.index(workers))
        self.scale.setCurrentIndex(SCALES.index(scale))
        self.texture.setCurrentIndex(TEXTURES.index(texture))
        self.record.setChecked(bool(data.get("record")) and self.record.isEnabled())
        if (
            data["profile"] == "max"
            and self.record.isChecked()
            and data.get("analysis") is True
        ):
            self.analysis.setChecked(True)
        self.refresh()

    def export_profile(self):
        docs = QStandardPaths.writableLocation(
            QStandardPaths.StandardLocation.DocumentsLocation
        )
        path, _ = QFileDialog.getSaveFileName(
            self,
            t("Profili dışa aktar"),
            str(Path(docs) / t("ayaz-profil.json")),
            t("Ayaz profili (*.json)"),
        )
        if not path:
            return
        try:
            Path(path).write_text(json.dumps(self.profile_data(), indent=2) + "\n")
        except OSError as e:
            QMessageBox.warning(
                self, "Ayaz", t("Profil kaydedilemedi.\n{error}").format(error=e)
            )

    def import_profile(self):
        path, _ = QFileDialog.getOpenFileName(
            self, t("Profili içe aktar"), "", t("Ayaz profili (*.json)")
        )
        if not path:
            return
        try:
            self.apply_profile(json.loads(Path(path).read_text()))
        except (OSError, ValueError) as e:
            QMessageBox.warning(
                self, "Ayaz", t("Profil yüklenemedi.\n{error}").format(error=e)
            )

    def about(self):
        QMessageBox.information(
            self,
            "Ayaz",
            t(
                "Nightcap {base} tabanlı bağımsız Linux başlatıcısı. Nightcap projesi, "
                "CoderDayton veya Roblox ile resmî bağlantısı yoktur ve onlar tarafından onaylanmamıştır."
                "\n\nApache License 2.0\nCopyright 2026 komaruworld\n"
                "Copyright 2026 CoderDayton and Nightcap contributors\n\n"
                "Ayaz: https://github.com/Orvii/ayaz\n"
                "Kaynak proje: https://github.com/CoderDayton/nightcap\n"
                "Lisans: ~/.local/share/ayaz/LICENSE"
            ).format(base=BASE_VERSION),
        )

    def measure_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        body = layout(page, space=16)
        setup = Landscape()
        setup.setObjectName("section")
        body.addWidget(setup)
        col = layout(setup, space=14, margin=23)
        col.addWidget(label(t("Performans ölçümü"), 22, weight=700))
        self.note = label(
            t(
                "Oyunu aç ve aynı sahnede kal. Kare verisi için başlatırken kaydı etkinleştir."
            ),
            14,
            "#e1e8fc",
        )
        self.note.setWordWrap(True)
        col.addWidget(self.note)
        buttons = layout(h=True)
        col.addLayout(buttons)
        self.single = button(t("15 saniye ölç"), lambda: self.begin(False), "start")
        self.double = button(
            t("Discord paylaşımını karşılaştır"), lambda: self.begin(True)
        )
        self.cancel = button(t("İptal"), self.stop)
        self.cancel.setEnabled(False)
        for b in [self.single, self.double, self.cancel]:
            buttons.addWidget(b)
        buttons.addStretch()
        self.trial = QLineEdit()
        self.trial.setPlaceholderText(t("Deneme notu, ör. Discord 720p30, FPS 90"))
        self.trial.setText(self.cfg.value("trial_note", ""))
        self.trial.setMinimumWidth(300)
        self.trial.textChanged.connect(lambda v: self.cfg.setValue("trial_note", v))
        buttons.addWidget(self.trial)
        self.bar = QProgressBar()
        self.bar.setRange(0, 20)
        self.bar.setValue(0)
        self.bar.setTextVisible(False)
        self.bar.setFixedHeight(6)
        col.addWidget(self.bar)
        result = card()
        body.addWidget(result, 1)
        r = layout(result, space=12, margin=22)
        r.addWidget(label(t("Ölçüm sonuçları"), 18, weight=700))
        self.report = QPlainTextEdit()
        self.report.setReadOnly(True)
        self.report.setPlaceholderText(
            t("CPU ve kare süresi sonuçları burada görünecek.")
        )
        r.addWidget(self.report)
        r.addWidget(
            label(
                t("CPU kullanımında %100 bir mantıksal işlemciyi temsil eder."),
                13,
                muted,
            )
        )
        past = card()
        body.addWidget(past, 1)
        h = layout(past, space=10, margin=22)
        top = layout(h=True)
        h.addLayout(top)
        top.addWidget(label(t("Ölçüm geçmişi"), 18, weight=700))
        top.addStretch()
        self.compare_button = button(
            t("Seçilen iki kaydı karşılaştır"), self.compare_history
        )
        top.addWidget(self.compare_button)
        top.addWidget(button(t("CSV"), self.export_history, "tab"))
        self.history = QListWidget()
        self.history.setSelectionMode(QListWidget.SelectionMode.MultiSelection)
        self.history.setMinimumHeight(110)
        self.history.setHorizontalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOff)
        self.history.setTextElideMode(Qt.TextElideMode.ElideRight)
        self.history.setUniformItemSizes(True)
        self.history.itemSelectionChanged.connect(self.history_selected)
        h.addWidget(self.history)
        self.load_history()
        self.tick = QTimer(self)
        self.tick.timeout.connect(self.step)
        self.active = False
        self.round = 0

    def load_history(self):
        if not hasattr(self, "history"):
            return
        self.history.clear()
        for entry in reversed(read_history()):
            when = datetime.fromtimestamp(entry.get("time", 0)).strftime(
                t("%d.%m.%Y") + " %H:%M"
            )
            if entry.get("kind") == "frames":
                text = t(
                    "{when}   •   {profile}   •   {fps} FPS   •   %1 {low}   •   P99 {p99} ms"
                ).format(
                    when=when,
                    profile=t(entry.get("profile", "")),
                    fps=number(entry.get("fps", 0)),
                    low=number(entry.get("low", 0)),
                    p99=number(entry.get("p99", 0), 2),
                )
            elif entry.get("kind") == "measure":
                text = self.measure_line(when, entry)
            else:
                text = f"{when}   •   CPU   •   {t(entry.get('title', ''))}"
            item = QListWidgetItem(text)
            item.setToolTip(text)
            item.setData(Qt.ItemDataRole.UserRole, entry)
            self.history.addItem(item)
        self.history_selected()

    def measure_line(self, when, e):
        launch = e.get("launch") or {}
        profile = t(launch.get("profile_name") or e.get("profile", "")) or "—"
        if launch.get("fps_target"):
            profile += f" {launch['fps_target']}"
        rounds = {
            "off": t("paylaşım kapalı"),
            "on": t("paylaşım açık"),
            "single": t("tek"),
        }
        parts = [when, e.get("note") or "—", rounds.get(e.get("round"), ""), profile]
        if e.get("fps") is not None:
            parts.append(f"{number(e['fps'])} FPS")
            if e.get("low") is not None:
                parts.append(f"%1 {number(e['low'])}")
            parts.append(f"P99 {number(e['p99'], 2)} ms")
        if e.get("ayaz_cpu") is not None:
            parts.append(f"CPU %{number(e['ayaz_cpu'], 0)}")
        if e.get("gpu_avg") is not None:
            parts.append(f"GPU %{number(e['gpu_avg'], 0)}")
        if e.get("vram_pct") is not None:
            parts.append(f"VRAM %{number(e['vram_pct'], 0)}")
        return "   •   ".join(p for p in parts if p)

    def export_history(self):
        docs = QStandardPaths.writableLocation(
            QStandardPaths.StandardLocation.DocumentsLocation
        )
        path, _ = QFileDialog.getSaveFileName(
            self,
            t("Ölçüm geçmişini dışa aktar"),
            str(Path(docs) / "ayaz-olcumler.csv"),
            "CSV (*.csv)",
        )
        if not path:
            return
        import csv

        try:
            with open(path, "w", newline="") as f:
                w = csv.writer(f)
                w.writerow(CSV_FIELDS)
                for entry in read_history(limit=100000):
                    w.writerow(csv_row(entry))
        except OSError as e:
            QMessageBox.warning(self, "Ayaz", t("Dosya kaydedilemedi.") + f"\n{e}")

    def history_selected(self):
        items = self.history.selectedItems()
        if len(items) == 1:
            entry = items[0].data(Qt.ItemDataRole.UserRole)
            if entry.get("kind") in ("cpu", "measure"):
                head = t(entry.get("title", ""))
                if entry.get("note"):
                    head += "   •   " + entry["note"]
                self.report.setPlainText(head + "\n" + entry.get("text", ""))
        self.compare_button.setEnabled(
            len(items) == 2
            and all(
                i.data(Qt.ItemDataRole.UserRole).get("fps") is not None for i in items
            )
        )

    def entry_label(self, e):
        launch = e.get("launch") or {}
        name = t(launch.get("profile_name") or e.get("profile", "")) or "—"
        if launch.get("fps_target"):
            name += f" {launch['fps_target']}"
        rounds = {"off": t("paylaşım kapalı"), "on": t("paylaşım açık")}
        extra = [x for x in (e.get("note"), rounds.get(e.get("round"))) if x]
        return name + (f" ({', '.join(extra)})" if extra else "")

    def compare_history(self):
        items = self.history.selectedItems()
        if len(items) != 2:
            return
        a, b = sorted(
            (i.data(Qt.ItemDataRole.UserRole) for i in items),
            key=lambda e: e.get("time", 0),
        )
        lines = [
            t("KAYIT KARŞILAŞTIRMASI"),
            t("Önce: {before}   Sonra: {after}").format(
                before=self.entry_label(a), after=self.entry_label(b)
            ),
        ]
        for key, name, digits, better in [
            ("fps", "Ortalama FPS", 1, 1),
            ("low", "En düşük %1", 1, 1),
            ("p99", "P99 kare süresi (ms)", 2, -1),
            ("jitter", "P99 − medyan (ms)", 2, -1),
            ("ayaz_cpu", "Ayaz CPU (%)", 1, -1),
            ("top_thread", "En yoğun iş parçacığı (%)", 1, -1),
            ("top_wait", "CPU sırası bekleme (%)", 1, -1),
            ("discord_cpu", "Discord CPU (%)", 1, -1),
            ("gpu_avg", "Ekran kartı (%)", 0, -1),
            ("vram_pct", "VRAM (%)", 0, -1),
        ]:
            if a.get(key) is None or b.get(key) is None:
                continue
            before, after = a[key], b[key]
            delta = after - before
            pct = f" ({number(delta / before * 100)}%)" if before else ""
            sign = "+" if delta >= 0 else ""
            verdict = (
                t("daha iyi")
                if delta * better > 0
                else t("daha kötü")
                if delta
                else t("aynı")
            )
            lines.append(
                f"{t(name)}: {number(before, digits)} → {number(after, digits)}   "
                f"{sign}{number(delta, digits)}{pct}   {verdict}"
            )
        self.report.setPlainText("\n".join(lines))

    def begin(self, pair):
        if not self.running:
            self.note.setText(
                t("Önce oyunu başlat. Oyun açıldığında ölçümü tekrar dene.")
            )
            self.poll()
            return
        self.pair = pair
        self.round = 0
        self.report.clear()
        self.single.setEnabled(False)
        self.cancel.setEnabled(True)
        if pair:
            self.prompt()
        else:
            self.go()

    def prompt(self):
        text = [
            "{n}. tur   •   Discord ekran paylaşımını kapat. Hazır olduğunda ölçümü başlat.",
            "{n}. tur   •   Discord ekran paylaşımını aç. Hazır olduğunda ölçümü başlat.",
        ][self.round]
        self.note.setText(t(text).format(n=self.round + 1))
        self.double.setText(t("Turu başlat"))
        self.double.setEnabled(True)
        self.double.clicked.disconnect()
        self.double.clicked.connect(self.go)

    def go(self):
        self.active = True
        self.double.setEnabled(False)
        self.elapsed = 0
        self.bar.setValue(0)
        self.note.setText(t("Oyuna dön. Ölçüm 5 saniye sonra başlayacak."))
        self.tick.start(1000)

    def step(self):
        self.elapsed += 1
        self.bar.setValue(min(self.elapsed, 20))
        if self.elapsed == 5:
            self.run("measure", self.done)
        if self.elapsed < 5:
            self.note.setText(
                t("Oyuna dön. Ölçüme {n} saniye kaldı.").format(n=5 - self.elapsed)
            )
        else:
            self.note.setText(
                t("Ölçüm sürüyor   •   {n} saniye kaldı.").format(
                    n=max(0, 20 - self.elapsed)
                )
            )

    def done(self, text, code):
        if not self.active:
            return
        self.tick.stop()
        self.active = False
        self.bar.setValue(20)
        title = (
            ["PAYLAŞIM KAPALI", "PAYLAŞIM AÇIK"][self.round]
            if self.pair
            else "TEK ÖLÇÜM"
        )
        text, data = split_record(text)
        self.report.appendPlainText(t(title) + "\n" + text + "\n")
        if not code:
            launch = self.last_launch()
            if launch.get("record") or data.get("frames"):
                launch = self.recorded_launch()
            add_history(
                {
                    "kind": "measure",
                    "time": time.time(),
                    "title": title,
                    "round": ["off", "on"][self.round] if self.pair else "single",
                    "note": self.trial.text().strip(),
                    "launch": launch,
                    "profile": launch.get("profile_name", ""),
                    "text": text,
                    **data,
                }
            )
            self.load_history()
        if self.pair and not code and not self.round:
            self.round = 1
            self.prompt()
        else:
            self.reset()
            self.note.setText(
                t("Ölçüm başarısız.")
                if code
                else t("Ölçüm tamamlandı. Sonuçları aşağıda inceleyebilirsin.")
            )

    def reset(self):
        self.active = False
        self.tick.stop()
        self.cancel.setEnabled(False)
        self.single.setEnabled(True)
        self.double.setEnabled(True)
        self.double.setText(t("Discord paylaşımını karşılaştır"))
        self.double.clicked.disconnect()
        self.double.clicked.connect(lambda: self.begin(True))

    def stop(self):
        self.reset()
        self.bar.setValue(0)
        self.note.setText(t("Ölçüm iptal edildi."))
        if "measure" in self.jobs:
            self.jobs["measure"].kill()

    def closeEvent(self, event):
        if self.busy:
            event.ignore()
            self.tab(3)
            return
        self.active = False
        for p in list(self.jobs.values()):
            p.kill()
            p.waitForFinished(500)
        event.accept()


STYLE = """
QWidget { background:#0e101b;color:#eff0fb;font:14px 'Inter'; }
QScrollArea {border:0;background:transparent;}
QScrollArea QScrollBar:vertical {background:#101321;width:6px;border:0;}
QScrollArea QScrollBar::handle:vertical {background:#454c68;min-height:30px;border-radius:3px;}
QScrollArea QScrollBar::add-line:vertical,QScrollArea QScrollBar::sub-line:vertical {height:0;}
QScrollArea QScrollBar::add-page:vertical,QScrollArea QScrollBar::sub-page:vertical {background:transparent;}
QScrollArea > QWidget > QWidget {background:transparent;}
QFrame#card {background:#191c2c;border:1px solid #2c3046;border-radius:18px;}
QLabel,QCheckBox {background:transparent;}
QPushButton,QComboBox {background:#24293d;border:1px solid #363d55;border-radius:10px;padding:11px 16px;font-weight:600;}
QPushButton:hover,QComboBox:hover {background:#30364d;border-color:#7a80a4;}
QPushButton:focus,QComboBox:focus,QCheckBox:focus {border:1px solid #89e7d6;}
QPushButton#tab {border:0;background:transparent;color:#a7adc5;padding:10px 16px;}
QPushButton#tab:checked {background:#262a40;color:#f4f6ff;}
QPushButton#tab:hover {color:#fff;}
QPushButton#start {background:#79efd1;color:#10231f;border:0;font-weight:700;font-size:15px;}
QPushButton#start:hover {background:#a1f9df;}
QPushButton:disabled,QPushButton#start:disabled,QComboBox:disabled,QCheckBox:disabled {color:#8188a1;background:#202438;}
QComboBox {padding:10px 14px;}
QComboBox::drop-down {border:0;width:32px;}
QComboBox QAbstractItemView {padding:5px;background:#25293e;color:white;selection-background-color:#3f4866;}
QCheckBox {spacing:10px;padding:4px 0;font-weight:550;}
QCheckBox::indicator {width:30px;height:16px;border-radius:9px;border:1px solid #5a617a;background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #c2cadf,stop:.45 #c2cadf,stop:.46 #3b415c,stop:1 #3b415c);}
QCheckBox::indicator:checked {border-color:#79efd1;background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #79efd1,stop:.53 #79efd1,stop:.54 #152b2b,stop:1 #152b2b);}
QPlainTextEdit {padding:14px;border:1px solid #303449;border-radius:10px;background:#101420;color:#d9e2ff;}
QLineEdit {background:#101420;border:1px solid #363d55;border-radius:10px;padding:10px 12px;color:#eff0fb;}
QLineEdit:focus {border-color:#89e7d6;}
QListWidget {padding:6px;border:1px solid #303449;border-radius:10px;background:#101420;color:#d9e2ff;}
QListWidget::item {padding:3px 6px;border-radius:6px;}
QListWidget::item:selected {background:#2c3550;color:#ffffff;}
QProgressBar {border:0;background:#31374f;border-radius:3px;}
QProgressBar::chunk {background:#79efd1;border-radius:3px;}
QToolTip {padding:6px;background:#232a41;color:white;border:1px solid #444b65;}
"""


def main():
    app = QApplication(["nightcap-perf"])
    app.setStyle("Fusion")
    app.setStyleSheet(STYLE)
    app.setDesktopFileName("nightcap-perf")
    panel = Panel()
    panel.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
