import math
import os
import sys
from datetime import datetime
from pathlib import Path

try:
    from PySide6.QtCore import QPointF, QProcess, QRectF, QSettings, Qt, QTimer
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
        QFrame,
        QHBoxLayout,
        QLabel,
        QMessageBox,
        QPlainTextEdit,
        QProgressBar,
        QPushButton,
        QStackedWidget,
        QToolTip,
        QVBoxLayout,
        QWidget,
    )
except ImportError:
    os.environ["NIGHTCAP_BASIC_MENU"] = "1"
    os.execv(sys.argv[1], [sys.argv[1]])

BIN = sys.argv[1]
APP = "io.github.CoderDayton.nightcap"
BUNDLE = Path.home() / ".local/share/ayaz/ayaz.flatpak"
DIGEST = "30a59b4751af70ba6c9106f7268c15dd98e13c1a97aa08907305f509a476aa50"
TRACE = Path.home() / ".var/app/io.github.CoderDayton.nightcap/cache/nightcap-perf.json"
C = QColor
center = Qt.AlignmentFlag.AlignCenter
AA = QPainter.RenderHint.Antialiasing
noPen = Qt.PenStyle.NoPen
mint = "#79efd1"
muted = "#a4acc4"
profiles = [
    ("Sabit FPS", "cap", "Ayaz", "Kareleri seçtiğin hedefe göre zamanlar."),
    ("Performans", "perf", "Ayaz", "Doku yükleme ve CPU optimizasyonları."),
    ("Otomatik", "auto", "Ayaz", "İşlemci sayısı ve OpenH264 durumuna göre seçer."),
    ("Yayın", "share", "Ayaz", "Discord paylaşımı için CPU beklemesini azaltır."),
    ("Rekabetçi", "play", "Ayaz", "VSync kapalı. Görüntüde yırtılma olabilir."),
    ("Standart", "base", "Ayaz", "Mevcut grafik ayarlarını kullanır."),
    ("Uyumluluk", "fallback", "Kararlı", "Orijinal kararlı sürümle açar."),
]
targets = [30, 45, 50, 60, 75, 90, 100, 120, 144, 165, 240]


def number(n, d=1):
    return f"{n:.{d}f}".replace(".", ",")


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
                self.rect(), center, "Kare kaydı aldığında grafik burada görünecek."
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
        self.setWindowTitle("Ayaz • Performans")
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
            ["Başlatıcı", "Ölçüm merkezi", "FastFlag", "Hesap ve kurulum"]
        ):
            b = button(txt, lambda _, i=i: self.tab(i), "tab")
            b.setCheckable(True)
            self.tabs.append(b)
            top.addWidget(b)
        top.addStretch()
        self.state = label("●   Hazır", 13, mint)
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
        info.addWidget(self.desc)
        info.addStretch()
        self.start = button("▶    Oyunu başlat", self.launch, "start")
        self.start.setFixedSize(205, 47)
        info.addWidget(self.start)
        row = layout(h=True, space=18)
        body.addLayout(row, 1)
        left, right = card(), card()
        row.addWidget(left, 40)
        row.addWidget(right, 60)
        a = layout(left, space=9, margin=21)
        a.addWidget(label("Oyun ayarları", 19, weight=700))
        a.addStretch()
        a.addWidget(label("Performans profili", 13, muted))
        self.profile = Selector()
        self.profile.addItems([p[0] for p in profiles])
        a.addWidget(self.profile)
        self.profile.setCurrentText(self.cfg.value("profile", "Sabit FPS"))
        a.addStretch()
        self.budget = label("", 13, muted)
        a.addWidget(self.budget)
        self.fps = Selector()
        self.fps.addItems([f"{n} FPS" for n in targets])
        a.addWidget(self.fps)
        self.fps.setCurrentText(self.cfg.value("fps", "120 FPS"))
        a.addStretch()
        self.record = QCheckBox("Kare sürelerini kaydet")
        self.record.setCursor(Qt.CursorShape.PointingHandCursor)
        a.addWidget(self.record)
        self.hint = label("", 12, muted)
        self.hint.setWordWrap(True)
        a.addWidget(self.hint)
        self.fps.currentIndexChanged.connect(self.refresh)
        self.profile.currentIndexChanged.connect(self.refresh)
        self.record.toggled.connect(self.refresh)
        r = layout(right, space=12, margin=21)
        line = layout(h=True)
        r.addLayout(line)
        line.addWidget(label("Son kayıt", 19, weight=700))
        line.addStretch()
        self.when = label("", 12, muted)
        line.addWidget(self.when)
        stats = layout(h=True)
        r.addLayout(stats)
        self.stats = []
        for title in ["Ortalama FPS", "En düşük %1", "P99 kare süresi"]:
            col = layout(space=3)
            stats.addLayout(col, 1)
            col.addWidget(label(title, 12, muted))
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

    def refresh(self):
        if hasattr(self, "login"):
            self.sync_hub()
        name, key, branch, description = profiles[self.profile.currentIndex()]
        fixed = key == "cap"
        fps = targets[self.fps.currentIndex()]
        self.fps.setEnabled(fixed)
        can = key in ("cap", "perf", "share")
        self.record.setEnabled(can)
        if not can:
            self.record.setChecked(False)
        self.badge.setText(
            f"{branch.upper()}  /  {name.replace('i', 'İ').upper() if not fixed else 'FPS HEDEFİ'}"
        )
        if self.flag_suffix():
            self.badge.setText(self.badge.text() + "   /   FASTFLAG")
        self.title.setText(f"{fps} FPS" if fixed else name)
        self.desc.setText(
            f"Hedef kare süresi  {number(1000 / fps, 2)} ms" if fixed else description
        )
        self.budget.setText(
            "FPS hedefi" if fixed else "FPS hedefi   ·   Sabit FPS profilinde etkin"
        )
        self.hint.setText(
            (
                "Önceki kaydın üzerine yazar."
                if self.record.isChecked()
                else "Ölçüm için bu seçeneği aç."
            )
            if can
            else "Kayıt için Sabit FPS, Performans veya Yayın seç."
        )
        self.cfg.setValue("profile", name)
        self.cfg.setValue("fps", self.fps.currentText())

    def mode(self):
        return self.base_mode() + self.flag_suffix()

    def base_mode(self):
        key = profiles[self.profile.currentIndex()][1]
        if key == "cap":
            return ("trace-" if self.record.isChecked() else "cap-") + str(
                targets[self.fps.currentIndex()]
            )
        if self.record.isChecked():
            return {"perf": "perf-record", "share": "record"}[key]
        return key

    def hub_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        body = layout(page, space=14)
        auth = Landscape()
        auth.setObjectName("section")
        body.addWidget(auth)
        a = layout(auth, space=12, margin=22)
        a.addWidget(label("Roblox hesabı", 21, weight=700))
        info = label(
            "İlk girişte Roblox penceresinde QR kodunu veya parolanı kullan. Kayıtlı oturumun varsa doğrudan devam edersin.",
            14,
            "#e1e8fc",
        )
        info.setWordWrap(True)
        a.addWidget(info)
        controls = layout(h=True)
        a.addLayout(controls)
        self.login = button(
            "Giriş yap veya devam et", lambda: self.launch(True), "start"
        )
        controls.addWidget(self.login)
        self.settings = button("Oyuncu ayarları  ↗", self.open_settings)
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
        header.addWidget(label("Kurulum ve güncelleme", 19, weight=700))
        header.addStretch()
        self.reload = button("Yenile", self.refresh_inventory, "tab")
        header.addWidget(self.reload)
        for key, title, desc in [
            ("ayaz", "Ayaz Player", "Yerel paket  •  Tüm Ayaz profilleri"),
            (
                "stable",
                "Uyumluluk paketi",
                "Orijinal kararlı sürüm  •  İsteğe bağlı",
            ),
        ]:
            row = layout(h=True, space=14)
            area.addLayout(row)
            col = layout(space=4)
            row.addLayout(col, 1)
            col.addWidget(label(title, 16, weight=650))
            col.addWidget(label(desc, 13, muted))
            self.versions[key] = label("", 13, mint)
            row.addWidget(self.versions[key])
            self.actions[key] = button("", lambda _, k=key: self.manage(k))
            self.actions[key].setMinimumWidth(150)
            row.addWidget(self.actions[key])
        self.notice = label("Kurulumlar kontrol ediliyor…", 13, muted)
        self.notice.setWordWrap(True)
        body.addWidget(self.notice)
        body.addStretch()
        body.addWidget(button("Başlatıcıya dön", lambda: self.tab(0), "tab"))
        self.inventory()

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
        self.known = not code
        for line in text.splitlines():
            fields = line.split()
            if len(fields) >= 2 and fields[0] == APP:
                self.packages[fields[1]] = fields[2] if len(fields) > 2 else "Kurulu"
        if code:
            self.result = "Flatpak bilgileri alınamadı. Flatpak kurulumunu kontrol et."
        self.sync_hub()

    def sync_hub(self):
        if not self.busy:
            tip = (
                "Kurulum ve güncelleme için önce oyunu kapat."
                if self.running
                else "Her iki sürüm de oyun ayarlarını ve oturumunu paylaşır."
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
        self.selection.setText(profiles[self.profile.currentIndex()][0])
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
            "Oyun açık"
            if self.running
            else "Başlatılıyor…"
            if self.pending
            else "Kurulumu aç"
            if self.known and not installed
            else "▶    Oyunu başlat"
        )
        for key, b in self.actions.items():
            exists = key in self.packages
            self.versions[key].setText(
                self.packages.get(key, "Kurulu değil") if self.known else "—"
            )
            b.setText(
                "Kur" if not exists else "Güncelle" if key == "stable" else "Kurulu"
            )
            b.setEnabled(ready and (not exists or key == "stable"))

    def open_settings(self):
        key = "ayaz" if "ayaz" in self.packages else "stable"
        ok, _ = QProcess.startDetached(
            "flatpak", ["run", "--user", "--branch=" + key, APP, "--settings"]
        )
        if not ok:
            self.notice.setText("Oyuncu ayarları açılamadı.")

    def manage(self, key):
        if not self.actions[key].isEnabled():
            return
        if key == "ayaz":
            import hashlib

            try:
                with BUNDLE.open("rb") as f:
                    valid = hashlib.file_digest(f, "sha256").hexdigest() == DIGEST
            except OSError:
                valid = False
            if not valid:
                self.notice.setText("Yerel Ayaz paketi eksik veya doğrulanamadı.")
                return
            args = ["install", "--bundle", str(BUNDLE)]
        elif "stable" in self.packages:
            args = ["update", APP + "//stable"]
        else:
            args = [
                "install",
                "--from",
                "https://coderdayton.github.io/nightcap/nightcap.flatpakref",
            ]
        self.busy = True
        self.sync_hub()
        self.notice.setText("Flatpak işlemi sürüyor. Lütfen Ayaz’ı açık tut.")
        self.run(
            "package",
            self.completed,
            [args[0], "--user", "--noninteractive", "-y", *args[1:]],
        )

    def completed(self, text, code):
        self.busy = False
        self.known = False
        self.result = (
            "Flatpak işlemi tamamlandı."
            if code == 0
            else "İşlem başarısız. " + (text[-220:] or "Flatpak kullanılamıyor.")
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
        if self.record.isChecked() and TRACE.exists():
            if (
                QMessageBox.question(
                    self,
                    "Yeni kayıt",
                    "Son kayıt değiştirilecek. Devam edilsin mi?",
                    QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
                    QMessageBox.StandardButton.No,
                )
                != QMessageBox.StandardButton.Yes
            ):
                return
        started = QProcess.startDetached(
            BIN, [("login-" if login else "") + self.mode()]
        )
        if not (started[0] if isinstance(started, tuple) else started):
            return QMessageBox.warning(self, "Ayaz", "Başlatıcı çalıştırılamadı.")
        self.pending = True
        self.sync_hub()
        self.state.setText("●   Başlatılıyor")
        QTimer.singleShot(5000, self.released)

    def run(self, mode, callback, flatpak=None):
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
        if flatpak:
            p.start("flatpak", flatpak)
        else:
            p.start(BIN, [mode])

    def poll(self):
        if self.isMinimized():
            return
        self.run("status", self.status)
        try:
            stat = TRACE.stat()
        except OSError:
            self.stamp = None
            self.chart("", 1)
            return
        if stat.st_mtime_ns != self.stamp and "dashboard" not in self.jobs:
            self.stamp = stat.st_mtime_ns
            self.run("dashboard", self.chart)

    def status(self, text, code):
        self.running = text == "true"
        self.checked = not code
        self.sync_hub()
        self.state.setText(
            "●   Durum alınamadı"
            if code
            else "●   Oyun açık"
            if self.running
            else "●   Hazır"
        )

    def chart(self, text, code):
        if code:
            self.graph.points = []
            self.when.clear()
            self.summary.setText("Henüz geçerli bir kayıt yok.")
            for w in self.stats:
                w.setText("—")
        else:
            fps, low, p99, jitter, seconds, n, *points = map(float, text.split())
            if self.stamp is None:
                return
            self.when.setText(
                datetime.fromtimestamp(self.stamp / 1e9).strftime("%d.%m.%Y  ·  %H:%M")
            )
            for w, s in zip(
                self.stats,
                [number(fps), number(low) if low >= 0 else "—", number(p99, 2) + " ms"],
                strict=True,
            ):
                w.setText(s)
            self.summary.setText(
                f"{int(n)} kare aralığı   •   P99 − medyan  {number(jitter, 2)} ms"
            )
            self.graph.points = points
            self.graph.seconds = seconds
        self.graph.update()

    def flag_suffix(self):
        aa = ["auto", "0", "2", "4"][self.aa.currentIndex()]
        grass = ["auto", "still", "off"][self.grass.currentIndex()]
        return "" if aa == grass == "auto" else f"+{aa}:{grass}"

    def flag_changed(self):
        active = bool(self.flag_suffix())
        self.tabs[2].setText("FastFlag  •" if active else "FastFlag")
        self.flag_state.setText(
            "Sonraki başlatmada uygulanacak" if active else "Ek ayar yok"
        )
        self.flag_reset.setEnabled(active)
        self.refresh()

    def reset_flags(self):
        self.aa.setCurrentIndex(0)
        self.grass.setCurrentIndex(0)

    def flag_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        root = layout(page, space=16)
        head = Landscape()
        head.setObjectName("section")
        root.addWidget(head)
        col = layout(head, space=12, margin=22)
        title = layout(h=True)
        col.addLayout(title)
        title.addWidget(label("Grafik seçenekleri", 20, weight=700))
        title.addStretch()
        self.flag_state = label("Ek ayar yok", 13, mint)
        title.addWidget(self.flag_state)
        explanation = label(
            "Yalnızca bu panelden başlatılan oyunlara uygulanır. Ayaz kapanınca seçimler sıfırlanır. Çalışan oyun etkilenmez.",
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
            c = layout(box, space=14, margin=22)
            c.addWidget(label(title, 17, weight=650))
            widget.addItems(items)
            c.addWidget(widget)
            hint = label(helptext, 13, muted)
            hint.setWordWrap(True)
            c.addWidget(hint)
            widget.currentIndexChanged.connect(self.flag_changed)
        actions = layout(h=True)
        root.addLayout(actions)
        self.flag_reset = button("Varsayılana dön", self.reset_flags)
        self.flag_reset.setEnabled(False)
        actions.addWidget(self.flag_reset)
        actions.addStretch()
        actions.addWidget(button("Başlatıcıya dön", lambda: self.tab(0), "start"))
        root.addStretch()
        foot = label(
            "Roblox’un izin listesi değişebilir. Android istemcisi bazı ayarları yok sayabilir. Bu seçenekler ping ayarı değildir.",
            13,
            muted,
        )
        foot.setWordWrap(True)
        root.addWidget(foot)
        about = button("Ayaz hakkında  ↗", self.about, "tab")
        root.addWidget(about)

    def about(self):
        QMessageBox.information(
            self,
            "Ayaz",
            "Nightcap 0.6.1 tabanlı bağımsız Linux başlatıcısı. Roblox ile resmî bağlantısı yoktur.\n\nApache License 2.0\nCopyright 2026 komaruworld\nCopyright 2026 CoderDayton and Nightcap contributors\n\nKaynak: https://github.com/CoderDayton/nightcap\nLisans: ~/.local/share/ayaz/LICENSE",
        )

    def measure_page(self):
        page = QWidget()
        self.stack.addWidget(page)
        body = layout(page, space=16)
        setup = Landscape()
        setup.setObjectName("section")
        body.addWidget(setup)
        col = layout(setup, space=14, margin=23)
        col.addWidget(label("Performans ölçümü", 22, weight=700))
        self.note = label(
            "Oyunu aç ve aynı sahnede kal. Kare verisi için başlatırken kaydı etkinleştir.",
            14,
            "#e1e8fc",
        )
        self.note.setWordWrap(True)
        col.addWidget(self.note)
        buttons = layout(h=True)
        col.addLayout(buttons)
        self.single = button("15 saniye ölç", lambda: self.begin(False), "start")
        self.double = button(
            "Discord paylaşımını karşılaştır", lambda: self.begin(True)
        )
        self.cancel = button("İptal", self.stop)
        self.cancel.setEnabled(False)
        for b in [self.single, self.double, self.cancel]:
            buttons.addWidget(b)
        buttons.addStretch()
        self.bar = QProgressBar()
        self.bar.setRange(0, 20)
        self.bar.setValue(0)
        self.bar.setTextVisible(False)
        self.bar.setFixedHeight(6)
        col.addWidget(self.bar)
        result = card()
        body.addWidget(result, 1)
        r = layout(result, space=12, margin=22)
        r.addWidget(label("Ölçüm sonuçları", 18, weight=700))
        self.report = QPlainTextEdit()
        self.report.setReadOnly(True)
        self.report.setPlaceholderText("CPU ve kare süresi sonuçları burada görünecek.")
        r.addWidget(self.report)
        r.addWidget(
            label(
                "CPU kullanımında %100 bir mantıksal işlemciyi temsil eder.", 13, muted
            )
        )
        self.tick = QTimer(self)
        self.tick.timeout.connect(self.step)
        self.active = False
        self.round = 0

    def begin(self, pair):
        if not self.running:
            self.note.setText("Önce oyunu başlat. Oyun açıldığında ölçümü tekrar dene.")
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
        action = ["kapat", "aç"][self.round]
        self.note.setText(
            f"{self.round + 1}. tur   •   Discord ekran paylaşımını {action}. Hazır olduğunda ölçümü başlat."
        )
        self.double.setText("Turu başlat")
        self.double.setEnabled(True)
        self.double.clicked.disconnect()
        self.double.clicked.connect(self.go)

    def go(self):
        self.active = True
        self.double.setEnabled(False)
        self.elapsed = 0
        self.bar.setValue(0)
        self.note.setText("Oyuna dön. Ölçüm 5 saniye sonra başlayacak.")
        self.tick.start(1000)

    def step(self):
        self.elapsed += 1
        self.bar.setValue(min(self.elapsed, 20))
        if self.elapsed == 5:
            self.run("measure", self.done)
        if self.elapsed < 5:
            self.note.setText(f"Oyuna dön. Ölçüme {5 - self.elapsed} saniye kaldı.")
        else:
            self.note.setText(
                f"Ölçüm sürüyor   •   {max(0, 20 - self.elapsed)} saniye kaldı."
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
        self.report.appendPlainText(title + "\n" + text + "\n")
        if self.pair and not code and not self.round:
            self.round = 1
            self.prompt()
        else:
            self.reset()
            self.note.setText(
                "Ölçüm başarısız."
                if code
                else "Ölçüm tamamlandı. Sonuçları aşağıda inceleyebilirsin."
            )

    def reset(self):
        self.active = False
        self.tick.stop()
        self.cancel.setEnabled(False)
        self.single.setEnabled(True)
        self.double.setEnabled(True)
        self.double.setText("Discord paylaşımını karşılaştır")
        self.double.clicked.disconnect()
        self.double.clicked.connect(lambda: self.begin(True))

    def stop(self):
        self.reset()
        self.bar.setValue(0)
        self.note.setText("Ölçüm iptal edildi.")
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
