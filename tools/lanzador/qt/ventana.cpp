#include "ventana.hpp"
#include "configuracion.hpp"
#include "mantenimiento.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLibraryInfo>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyle>
#include <QThread>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <iterator>
#include <optional>
#include <utility>

namespace {
constexpr struct {
    const char *id;
    const char *pt;
    const char *es;
    const char *en;
} filasRequisitos[] = {
    {"cpu", "Processador", "Procesador", "Processor"},
    {"gpu", "Vulkan / GPU", "Vulkan / GPU", "Vulkan / GPU"},
    {"herramientas", "Compilador", "Compilador", "Compiler"},
    {"ram", "Memória RAM", "Memoria RAM", "Memory"},
    {"disco", "Espaço em Disco", "Espacio en Disco", "Disk Space"},
};

QSettings ajustesLanzador()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope, "payback3", "lanzador-qt");
}

bool esImportacion(const QString &accion)
{
    return accion == "adb-importar" || accion == "adb-instalar";
}

QToolButton *desplegable(const QString &nombre, QWidget *contenido)
{
    auto *boton = new QToolButton;
    boton->setObjectName(nombre);
    boton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    boton->setArrowType(Qt::RightArrow);
    boton->setCheckable(true);
    boton->setAutoRaise(true);
    boton->setFocusPolicy(Qt::StrongFocus);
    contenido->hide();
    QObject::connect(boton, &QToolButton::toggled, contenido, [boton, contenido](bool abierto) {
        boton->setArrowType(abierto ? Qt::DownArrow : Qt::RightArrow);
        contenido->setVisible(abierto);
    });
    return boton;
}

QLabel *etiqueta(const QString &texto = {})
{
    auto *label = new QLabel(texto);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QLabel *crearBadgePaso(const QString &num)
{
    auto *b = new QLabel(num);
    b->setFixedSize(28, 28);
    b->setAlignment(Qt::AlignCenter);
    b->setProperty("stepState", "pending");
    b->setObjectName("stepBadge");
    return b;
}

void setStepState(QLabel *b, const char *st, const QString &txt)
{
    b->setText(txt);
    if (b->property("stepState").toString() != st) {
        b->setProperty("stepState", st);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}

QString qssTema(bool oscura)
{
    if (oscura) {
        return R"(
QWidget {
    background-color: #121216;
    color: #ececf1;
    font-family: "Inter", "Noto Sans", "Segoe UI", sans-serif;
    font-size: 13px;
}
QWidget#sidebar {
    background-color: #0b0b0e;
    border-right: 1px solid #1d1d24;
}
QWidget#bottomBar {
    background-color: #0b0b0e;
    border-top: 1px solid #1d1d24;
}
QLabel {
    background: transparent;
}
QLabel#brandTitle {
    color: #ffffff;
    font-size: 20px;
    font-weight: 900;
    font-style: italic;
    letter-spacing: 1px;
}
QLabel#brandPill {
    background-color: #ff6b1a;
    color: #0b0b0e;
    border-radius: 4px;
    padding: 2px 7px;
    font-size: 9px;
    font-weight: 800;
    letter-spacing: 0.8px;
}
QLabel#pageTitle {
    color: #ffffff;
    font-size: 22px;
    font-weight: 800;
}
QLabel#pageSub {
    color: #9395a5;
    font-size: 13px;
}
QLabel#cardTitle {
    color: #f4f4f8;
    font-size: 14px;
    font-weight: 700;
}
QLabel#cardTitleAccent {
    color: #ff7b2e;
    font-size: 14px;
    font-weight: 700;
}
QLabel#cardSub {
    color: #8c8e9e;
    font-size: 12px;
}
QLabel#mutedSmall {
    color: #77798a;
    font-size: 11px;
}
QFrame#stepCard {
    background-color: #18181e;
    border: 1px solid #24242d;
    border-radius: 10px;
}
QFrame#stepCard:hover {
    border-color: #323240;
}
QFrame#summaryCard {
    background-color: #15151b;
    border: 1px solid #24242e;
    border-radius: 10px;
}
QFrame#errorCard {
    background-color: #261418;
    border: 1px solid #6b222c;
    border-radius: 10px;
}
QLabel#stepBadge {
    border-radius: 7px;
    font-weight: 800;
    font-size: 13px;
}
QLabel#stepBadge[stepState="active"] {
    background-color: #ff6b1a;
    color: #0b0b0e;
}
QLabel#stepBadge[stepState="done"] {
    background-color: #1b5e34;
    color: #6ee79a;
    border: 1px solid #268449;
}
QLabel#stepBadge[stepState="pending"] {
    background-color: #25252f;
    color: #9395a5;
}
QPushButton#navBtn {
    background: transparent;
    border: none;
    border-radius: 8px;
    color: #a1a3b2;
    text-align: left;
    padding: 9px 12px;
    font-size: 13px;
    font-weight: 600;
}
QPushButton#navBtn:hover {
    background-color: #17171d;
    color: #ffffff;
}
QPushButton#navBtn[navActive="true"] {
    background-color: #1c1c24;
    color: #ff7b2e;
}
QPushButton#accentBtn, QToolButton#cambiarApk {
    background-color: #ff6b1a;
    color: #0d0d10;
    border: none;
    border-radius: 7px;
    padding: 7px 14px;
    font-weight: 800;
    font-size: 12px;
}
QPushButton#accentBtn:hover, QToolButton#cambiarApk:hover {
    background-color: #ff823d;
}
QPushButton#accentBtn:disabled, QToolButton#cambiarApk:disabled {
    background-color: #25252f;
    color: #666878;
}
QPushButton#ghostBtn {
    background-color: #22222b;
    color: #dcdce4;
    border: 1px solid #2f2f3c;
    border-radius: 7px;
    padding: 7px 12px;
    font-weight: 600;
    font-size: 12px;
}
QPushButton#ghostBtn:hover {
    background-color: #2b2b36;
    border-color: #414152;
    color: #ffffff;
}
QPushButton#ghostBtn:disabled {
    background-color: #191920;
    color: #5b5d6c;
    border-color: #23232c;
}
QPushButton#principal {
    background-color: #ff6b1a;
    color: #0b0b0e;
    border: none;
    border-radius: 8px;
    padding: 9px 26px;
    font-size: 13px;
    font-weight: 900;
    letter-spacing: 0.4px;
}
QPushButton#principal:hover {
    background-color: #ff833e;
}
QPushButton#principal:pressed {
    background-color: #e2580e;
}
QPushButton#principal:disabled {
    background-color: #22222b;
    color: #696b7a;
    border: 1px solid #2d2d39;
}
QComboBox {
    background-color: #1f1f27;
    color: #ececf1;
    border: 1px solid #30303e;
    border-radius: 6px;
    padding: 5px 10px;
    min-height: 20px;
}
QComboBox:hover {
    border-color: #ff6b1a;
}
QComboBox::drop-down {
    border: none;
    width: 22px;
}
QComboBox QAbstractItemView {
    background-color: #1a1a22;
    color: #ececf1;
    border: 1px solid #30303e;
    selection-background-color: #ff6b1a;
    selection-color: #0b0b0e;
}
QProgressBar#avance {
    background-color: #23232e;
    border: none;
    border-radius: 4px;
    height: 8px;
}
QProgressBar#avance::chunk {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #ff5e14, stop:1 #ff9933);
    border-radius: 4px;
}
QScrollArea {
    background: transparent;
    border: none;
}
QScrollBar:vertical {
    background: transparent;
    width: 8px;
}
QScrollBar::handle:vertical {
    background: #2b2b36;
    border-radius: 4px;
    min-height: 24px;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0px;
}
QLabel#versionCard {
    background-color: #14141a;
    border: 1px solid #22222c;
    border-radius: 8px;
    padding: 7px 10px;
    color: #8f91a2;
    font-size: 11px;
    font-weight: 600;
}
QToolButton#cambiarApk::menu-indicator {
    image: none;
    width: 0px;
}
QLabel#sysBadge {
    background-color: #ff6b1a;
    color: #0b0b0e;
    border-radius: 11px;
    font-size: 11px;
    font-weight: 800;
}
QLabel#sysBadge[ok="true"] {
    background-color: #1b5e34;
    color: #6ee79a;
}
QLabel#error {
    color: #ff8e99;
    font-weight: 700;
}
QLabel#aviso {
    color: #f6b954;
    font-weight: 600;
}
QMenu {
    background-color: #1a1a22;
    color: #ececf1;
    border: 1px solid #30303e;
    padding: 4px;
}
QMenu::item {
    padding: 6px 14px;
    border-radius: 4px;
}
QMenu::item:selected {
    background-color: #ff6b1a;
    color: #0b0b0e;
}
)";
    }

    // Light modern theme
    return R"(
QWidget {
    background-color: #f4f5f8;
    color: #1a1d24;
    font-family: "Inter", "Noto Sans", "Segoe UI", sans-serif;
    font-size: 13px;
}
QWidget#sidebar {
    background-color: #eaedf2;
    border-right: 1px solid #d7dbe4;
}
QWidget#bottomBar {
    background-color: #eaedf2;
    border-top: 1px solid #d7dbe4;
}
QLabel { background: transparent; }
QLabel#brandTitle { color: #12141a; font-size: 20px; font-weight: 900; font-style: italic; letter-spacing: 1px; }
QLabel#brandPill { background-color: #ff6b1a; color: #ffffff; border-radius: 4px; padding: 2px 7px; font-size: 9px; font-weight: 800; }
QLabel#pageTitle { color: #12141a; font-size: 22px; font-weight: 800; }
QLabel#pageSub, QLabel#cardSub, QLabel#mutedSmall { color: #5b6170; font-size: 12px; }
QLabel#cardTitle { color: #181b22; font-size: 14px; font-weight: 700; }
QLabel#cardTitleAccent { color: #e2580e; font-size: 14px; font-weight: 700; }
QFrame#stepCard, QFrame#summaryCard { background-color: #ffffff; border: 1px solid #dcdfe8; border-radius: 10px; }
QFrame#errorCard { background-color: #fff0f2; border: 1px solid #f0a8b2; border-radius: 10px; }
QLabel#stepBadge { border-radius: 7px; font-weight: 800; font-size: 13px; }
QLabel#stepBadge[stepState="active"] { background-color: #ff6b1a; color: #ffffff; }
QLabel#stepBadge[stepState="done"] { background-color: #dcfce7; color: #15803d; border: 1px solid #86efac; }
QLabel#stepBadge[stepState="pending"] { background-color: #e4e7ef; color: #5b6170; }
QPushButton#navBtn { background: transparent; border: none; border-radius: 8px; color: #474d5c; text-align: left; padding: 9px 12px; font-weight: 600; }
QPushButton#navBtn:hover { background-color: #dfe3ec; color: #12141a; }
QPushButton#navBtn[navActive="true"] { background-color: #ffffff; color: #e2580e; }
QPushButton#accentBtn, QToolButton#cambiarApk, QPushButton#principal { background-color: #ff6b1a; color: #ffffff; border: none; border-radius: 7px; padding: 7px 16px; font-weight: 800; }
QPushButton#principal { padding: 9px 26px; font-size: 13px; }
QPushButton#accentBtn:hover, QPushButton#principal:hover { background-color: #e6590e; }
QPushButton#principal:disabled, QPushButton#accentBtn:disabled { background-color: #d6dae3; color: #7e8596; }
QPushButton#ghostBtn { background-color: #eef0f5; color: #20242e; border: 1px solid #d1d5e0; border-radius: 7px; padding: 7px 12px; font-weight: 600; }
QComboBox { background-color: #ffffff; color: #1a1d24; border: 1px solid #cfd4e0; border-radius: 6px; padding: 5px 10px; }
QProgressBar#avance { background-color: #e2e5ee; border: none; border-radius: 4px; height: 8px; }
QProgressBar#avance::chunk { background-color: #ff6b1a; border-radius: 4px; }
QScrollArea { background: transparent; border: none; }
QLabel#versionCard { background-color: #ffffff; border: 1px solid #d7dbe4; border-radius: 8px; padding: 7px 10px; color: #5b6170; font-size: 11px; }
QToolButton#cambiarApk::menu-indicator { image: none; width: 0px; }
QLabel#sysBadge { background-color: #ff6b1a; color: #ffffff; border-radius: 11px; font-size: 11px; font-weight: 800; }
QLabel#sysBadge[ok="true"] { background-color: #dcfce7; color: #15803d; }
QLabel#error { color: #c81e2f; font-weight: 700; }
QLabel#aviso { color: #b45309; font-weight: 600; }
)";
}

struct ColaRegistro {
    QString datos;
    bool truncado = false;
};

std::optional<ColaRegistro> leerRegistro(const QString &ruta)
{
    if (!QFileInfo(ruta).isFile())
        return std::nullopt;
    QFile fichero(ruta);
    if (!fichero.open(QIODevice::ReadOnly))
        return std::nullopt;

    constexpr qint64 maxBytes = 64 * 1024;
    const auto inicio = qMax(qint64(0), fichero.size() - maxBytes);
    if (!fichero.seek(inicio))
        return std::nullopt;

    auto datos = fichero.read(maxBytes);
    if (fichero.error() != QFile::NoError)
        return std::nullopt;
    return ColaRegistro{QString::fromUtf8(datos).replace(QChar(0), QChar::ReplacementCharacter), inicio != 0};
}

} // namespace

Ventana::Ventana(ComandoMotor comando, const QString &ruta, bool espanolSistema)
    : comando(std::move(comando)), motor(this->comando), espanolSistema(espanolSistema),
      idiomaSistema(QLocale::system().language() == QLocale::Portuguese ? Idioma::Pt
                    : (espanolSistema ? Idioma::Es : Idioma::En)),
      idiomaActual(idiomaSistema), espanol(espanolSistema),
      paletaSistema(QApplication::palette())
{
    setWindowTitle("Reckoning Launcher");
    resize(920, 610);
    setMinimumSize(740, 520);
    const auto documentos = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    ultimaCarpeta = documentos.isEmpty() ? QDir::homePath() : documentos;
    if (!ruta.isEmpty())
        rutaNueva = QDir::current().absoluteFilePath(ruta);

    // ==================== LEFT SIDEBAR (VODKA STYLE) ====================
    auto *sidebar = new QWidget;
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(218);
    auto *sideLay = new QVBoxLayout(sidebar);
    sideLay->setContentsMargins(16, 18, 16, 14);
    sideLay->setSpacing(6);

    auto *marca = new QLabel("RECKONING");
    marca->setObjectName("brandTitle");
    badgeEdicion = new QLabel("LEGACY EDITION");
    badgeEdicion->setObjectName("brandPill");
    badgeEdicion->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    sideLay->addWidget(marca);
    sideLay->addWidget(badgeEdicion);
    sideLay->addSpacing(14);

    navJogar = new QPushButton;
    navJogar->setObjectName("navBtn");
    navJogar->setCursor(Qt::PointingHandCursor);
    connect(navJogar, &QPushButton::clicked, this, [this] { cambiarPagina(0); });

    configuracion = new QPushButton;
    configuracion->setObjectName("navBtn");
    configuracion->setCursor(Qt::PointingHandCursor);
    connect(configuracion, &QPushButton::clicked, this, [this] {
        auto *dialogo = new Configuracion(this->comando, espanol, this);
        dialogo->setLocale(locale());
        dialogo->open();
    });

    mantenimiento = new QPushButton;
    mantenimiento->setObjectName("navBtn");
    mantenimiento->setCursor(Qt::PointingHandCursor);
    connect(mantenimiento, &QPushButton::clicked, this, [this] {
        auto *dialogo = new Mantenimiento(this->comando, espanol, this);
        dialogo->setLocale(locale());
        connect(dialogo, &QDialog::finished, this, [this] { arrancar(); });
        dialogo->open();
        dialogo->listar();
    });

    auto *sysNavRow = new QHBoxLayout;
    sysNavRow->setContentsMargins(0, 0, 0, 0);
    sysNavRow->setSpacing(4);
    navSistema = new QPushButton;
    navSistema->setObjectName("navBtn");
    navSistema->setCursor(Qt::PointingHandCursor);
    connect(navSistema, &QPushButton::clicked, this, [this] { cambiarPagina(1); });
    badgeSistema = new QLabel("…");
    badgeSistema->setObjectName("sysBadge");
    badgeSistema->setFixedSize(22, 22);
    badgeSistema->setAlignment(Qt::AlignCenter);
    sysNavRow->addWidget(navSistema, 1);
    sysNavRow->addWidget(badgeSistema, 0, Qt::AlignVCenter);

    verRegistro = new QPushButton;
    verRegistro->setObjectName("navBtn");
    verRegistro->setCursor(Qt::PointingHandCursor);
    connect(verRegistro, &QPushButton::clicked, this, &Ventana::abrirRegistro);

    sideLay->addWidget(navJogar);
    sideLay->addWidget(configuracion);
    sideLay->addWidget(mantenimiento);
    sideLay->addLayout(sysNavRow);
    sideLay->addWidget(verRegistro);
    sideLay->addStretch(1);

    // Compact theme + language selectors in sidebar footer
    etiquetaIdioma = etiqueta();
    etiquetaIdioma->setObjectName("mutedSmall");
    idioma = new QComboBox;
    idioma->setObjectName("idioma");
    idioma->addItem(QString(), "sistema");
    idioma->addItem("Português (BR)", "pt");
    idioma->addItem("Español", "es");
    idioma->addItem("English", "en");
    idioma->setCurrentIndex(qMax(0, idioma->findData(ajustesLanzador().value("idioma", "sistema"))));

    etiquetaTema = etiqueta();
    etiquetaTema->setObjectName("mutedSmall");
    tema = new QComboBox;
    tema->setObjectName("tema");
    tema->addItems({"", "", ""});
    const int temaGuardado = ajustesLanzador().value("tema_ui", 0).toInt(); // 0=Reckoning Dark, 1=Light, 2=System
    tema->setCurrentIndex(qBound(0, temaGuardado, 2));
    connect(tema, &QComboBox::currentIndexChanged, this, [this](int opcion) {
        ajustesLanzador().setValue("tema_ui", opcion);
        aplicarEstilo(opcion);
        actualizarRequisitos();
    });

    version = etiqueta();
    version->setObjectName("versionCard");
    afiliacion = etiqueta();
    afiliacion->setObjectName("mutedSmall");

    sideLay->addWidget(etiquetaIdioma);
    sideLay->addWidget(idioma);
    sideLay->addSpacing(4);
    sideLay->addWidget(etiquetaTema);
    sideLay->addWidget(tema);
    sideLay->addSpacing(8);
    sideLay->addWidget(version);
    sideLay->addWidget(afiliacion);

    // ==================== RIGHT CONTENT: STACKED PAGES ====================
    paginas = new QStackedWidget;

    // ---------- PAGE 0: VODKA-STYLE SETUP & PLAY ----------
    auto *page0Inner = new QWidget;
    auto *p0Lay = new QVBoxLayout(page0Inner);
    p0Lay->setContentsMargins(28, 24, 28, 20);
    p0Lay->setSpacing(12);

    titulo = etiqueta();
    titulo->setObjectName("pageTitle");
    detalle = etiqueta();
    detalle->setObjectName("pageSub");
    p0Lay->addWidget(titulo);
    p0Lay->addWidget(detalle);
    p0Lay->addSpacing(4);

    // STEP 1 CARD: Choose Official or Mod APK
    auto *card1 = new QFrame;
    card1->setObjectName("stepCard");
    auto *c1Lay = new QHBoxLayout(card1);
    c1Lay->setContentsMargins(16, 14, 16, 14);
    c1Lay->setSpacing(14);
    badgePaso1 = crearBadgePaso("1");
    auto *c1Text = new QVBoxLayout;
    c1Text->setSpacing(3);
    tituloPaso1 = etiqueta();
    tituloPaso1->setObjectName("cardTitleAccent");
    descPaso1 = etiqueta();
    descPaso1->setObjectName("cardSub");
    seleccion = etiqueta();
    seleccion->setObjectName("mutedSmall");
    seleccion->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    c1Text->addWidget(tituloPaso1);
    c1Text->addWidget(descPaso1);
    c1Text->addWidget(seleccion);

    archivo = new QPushButton;
    archivo->setObjectName("accentBtn");
    archivo->setCursor(Qt::PointingHandCursor);
    carpeta = new QPushButton;
    carpeta->setObjectName("ghostBtn");
    carpeta->setCursor(Qt::PointingHandCursor);
    telefono = new QPushButton;
    telefono->setObjectName("ghostBtn");
    telefono->setCursor(Qt::PointingHandCursor);
    connect(archivo, &QPushButton::clicked, this, [this] { elegir(false); });
    connect(carpeta, &QPushButton::clicked, this, [this] { elegir(true); });
    connect(telefono, &QPushButton::clicked, this, [this] { iniciar("adb-importar"); });

    cambiarApk = new QToolButton;
    cambiarApk->setObjectName("cambiarApk");
    cambiarApk->setCursor(Qt::PointingHandCursor);
    cambiarApk->setPopupMode(QToolButton::InstantPopup);
    auto *tiposApk = new QMenu(cambiarApk);
    cambiarArchivo = tiposApk->addAction(QString());
    cambiarCarpeta = tiposApk->addAction(QString());
    cambiarTelefono = tiposApk->addAction(QString());
    connect(cambiarArchivo, &QAction::triggered, this, [this] { elegir(false); });
    connect(cambiarCarpeta, &QAction::triggered, this, [this] { elegir(true); });
    connect(cambiarTelefono, &QAction::triggered, this, [this] { iniciar("adb-importar"); });
    cambiarApk->setMenu(tiposApk);

    auto *c1Btns = new QHBoxLayout;
    c1Btns->setSpacing(6);
    c1Btns->addWidget(archivo);
    c1Btns->addWidget(carpeta);
    c1Btns->addWidget(telefono);
    c1Btns->addWidget(cambiarApk);

    c1Lay->addWidget(badgePaso1, 0, Qt::AlignTop);
    c1Lay->addLayout(c1Text, 1);
    c1Lay->addLayout(c1Btns);
    p0Lay->addWidget(card1);

    // STEP 2 CARD: Graphics & Performance Preset
    auto *card2 = new QFrame;
    card2->setObjectName("stepCard");
    auto *c2Lay = new QHBoxLayout(card2);
    c2Lay->setContentsMargins(16, 14, 16, 14);
    c2Lay->setSpacing(14);
    badgePaso2 = crearBadgePaso("✓");
    setStepState(badgePaso2, "done", "✓");
    auto *c2Text = new QVBoxLayout;
    c2Text->setSpacing(3);
    tituloPaso2 = etiqueta();
    tituloPaso2->setObjectName("cardTitle");
    descPaso2 = etiqueta();
    descPaso2->setObjectName("cardSub");
    c2Text->addWidget(tituloPaso2);
    c2Text->addWidget(descPaso2);

    predefinicion = new QComboBox;
    predefinicion->setObjectName("predefinicion");
    predefinicion->setMinimumWidth(250);
    predefinicion->installEventFilter(this);
    predefinicion->addItem("", "legacy_540p");
    predefinicion->addItem("", "equilibrado_720p");
    predefinicion->addItem("", "hd_900p");
    predefinicion->addItem("", "fhd_1080p");
    predefinicion->addItem("", "auto");
    const auto predefGuardada = ajustesLanzador().value("predefinicion", "equilibrado_720p").toString();
    predefinicion->setCurrentIndex(qMax(0, predefinicion->findData(predefGuardada)));
    connect(predefinicion, &QComboBox::activated, this, [this](int idx) {
        const auto id = predefinicion->itemData(idx).toString();
        ajustesLanzador().setValue("predefinicion", id);
        if (accion.isEmpty() && !id.isEmpty())
            iniciar("preset-aplicar", id);
    });

    c2Lay->addWidget(badgePaso2, 0, Qt::AlignTop);
    c2Lay->addLayout(c2Text, 1);
    c2Lay->addWidget(predefinicion);
    p0Lay->addWidget(card2);

    // STEP 3 CARD: Recompilation & BC7 Textures Status
    auto *card3 = new QFrame;
    card3->setObjectName("stepCard");
    auto *c3Outer = new QVBoxLayout(card3);
    c3Outer->setContentsMargins(16, 14, 16, 14);
    c3Outer->setSpacing(10);
    auto *c3Top = new QHBoxLayout;
    c3Top->setSpacing(14);
    badgePaso3 = crearBadgePaso("3");
    auto *c3Text = new QVBoxLayout;
    c3Text->setSpacing(3);
    tituloPaso3 = etiqueta();
    tituloPaso3->setObjectName("cardTitle");
    descPaso3 = etiqueta();
    descPaso3->setObjectName("cardSub");
    c3Text->addWidget(tituloPaso3);
    c3Text->addWidget(descPaso3);
    c3Top->addWidget(badgePaso3, 0, Qt::AlignTop);
    c3Top->addLayout(c3Text, 1);
    avance = new QProgressBar;
    avance->setObjectName("avance");
    avance->setTextVisible(false);
    avance->setFixedHeight(8);
    c3Outer->addLayout(c3Top);
    c3Outer->addWidget(avance);
    p0Lay->addWidget(card3);

    // SYSTEM SUMMARY STRIP (like VODKA's NVIDIA profile review banner!)
    cardResumenSys = new QFrame;
    cardResumenSys->setObjectName("summaryCard");
    auto *sumLay = new QHBoxLayout(cardResumenSys);
    sumLay->setContentsMargins(16, 12, 16, 12);
    sumLay->setSpacing(12);
    textoResumenSys = etiqueta();
    textoResumenSys->setObjectName("cardSub");
    btnRevisarSys = new QPushButton;
    btnRevisarSys->setObjectName("ghostBtn");
    btnRevisarSys->setCursor(Qt::PointingHandCursor);
    connect(btnRevisarSys, &QPushButton::clicked, this, [this] { cambiarPagina(1); });
    sumLay->addWidget(textoResumenSys, 1);
    sumLay->addWidget(btnRevisarSys);
    p0Lay->addWidget(cardResumenSys);

    // NOTICE / ERROR CARD
    nota = etiqueta();
    nota->setObjectName("aviso");
    p0Lay->addWidget(nota);

    cardError = new QFrame;
    cardError->setObjectName("errorCard");
    auto *errLay = new QVBoxLayout(cardError);
    errLay->setContentsMargins(14, 12, 14, 12);
    errLay->setSpacing(8);
    error = etiqueta();
    error->setObjectName("error");
    error->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    panelFallo = new QWidget;
    auto *contenidoFallo = new QVBoxLayout(panelFallo);
    contenidoFallo->setContentsMargins(8, 0, 0, 0);
    datosFallo = etiqueta();
    datosFallo->setObjectName("mutedSmall");
    datosFallo->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    abrirCarpetaRegistro = new QPushButton;
    abrirCarpetaRegistro->setObjectName("ghostBtn");
    connect(abrirCarpetaRegistro, &QPushButton::clicked, this, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(registroJuego).absolutePath()));
    });
    contenidoFallo->addWidget(datosFallo);
    contenidoFallo->addWidget(abrirCarpetaRegistro, 0, Qt::AlignLeft);
    detallesFallo = desplegable("detallesFallo", panelFallo);
    errLay->addWidget(error);
    errLay->addWidget(detallesFallo, 0, Qt::AlignLeft);
    errLay->addWidget(panelFallo);
    p0Lay->addWidget(cardError);
    p0Lay->addStretch(1);

    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(page0Inner);
    paginas->addWidget(scroll);

    // ---------- PAGE 1: SYSTEM & HARDWARE REQUIREMENTS ----------
    auto *page1Inner = new QWidget;
    auto *p1Lay = new QVBoxLayout(page1Inner);
    p1Lay->setContentsMargins(28, 24, 28, 20);
    p1Lay->setSpacing(12);

    auto *p1Head = new QHBoxLayout;
    auto *p1HeadText = new QVBoxLayout;
    p1HeadText->setSpacing(3);
    tituloSistema = etiqueta();
    tituloSistema->setObjectName("pageTitle");
    descSistema = etiqueta();
    descSistema->setObjectName("pageSub");
    p1HeadText->addWidget(tituloSistema);
    p1HeadText->addWidget(descSistema);
    comprobar = new QPushButton;
    comprobar->setObjectName("ghostBtn");
    comprobar->setCursor(Qt::PointingHandCursor);
    connect(comprobar, &QPushButton::clicked, this, [this] { arrancar(); });
    p1Head->addLayout(p1HeadText, 1);
    p1Head->addWidget(comprobar, 0, Qt::AlignTop);
    p1Lay->addLayout(p1Head);

    auto *reqCard = new QFrame;
    reqCard->setObjectName("stepCard");
    auto *tabla = new QGridLayout(reqCard);
    tabla->setContentsMargins(16, 14, 16, 14);
    tabla->setHorizontalSpacing(12);
    tabla->setVerticalSpacing(10);
    int fila = 0;
    for (const auto &requisito : filasRequisitos) {
        const auto id = QString::fromLatin1(requisito.id);
        auto *nombre = etiqueta();
        nombre->setObjectName("cardTitle");
        auto *icono = new QLabel;
        icono->setFixedSize(20, 20);
        icono->setAlignment(Qt::AlignCenter);
        auto *det = etiqueta();
        det->setObjectName("cardSub");
        tabla->addWidget(icono, fila, 0, Qt::AlignTop);
        tabla->addWidget(nombre, fila, 1, Qt::AlignTop);
        tabla->addWidget(det, fila++, 2);
        requisitos.insert(id, {nombre, icono, det});
    }
    tabla->setColumnStretch(2, 1);
    p1Lay->addWidget(reqCard);

    // Compiler threads card
    auto *thrCard = new QFrame;
    thrCard->setObjectName("stepCard");
    auto *thrLay = new QVBoxLayout(thrCard);
    thrLay->setContentsMargins(16, 14, 16, 14);
    thrLay->setSpacing(8);
    auto *filaHilos = new QHBoxLayout;
    hilos = new QComboBox;
    hilos->setObjectName("hilos");
    hilos->installEventFilter(this);
    etiquetaHilos = etiqueta();
    etiquetaHilos->setObjectName("cardTitle");
    etiquetaHilos->setBuddy(hilos);
    trabajos = qMax(0, qEnvironmentVariableIntValue("PB3_TRABAJOS"));
    if (!trabajos)
        trabajos = qMax(0, ajustesLanzador().value("hilos", 0).toInt());
    connect(hilos, &QComboBox::activated, this, [this](int opcion) {
        trabajos = opcion;
        ajustesLanzador().setValue("hilos", trabajos);
        actualizarHilos();
    });
    filaHilos->addWidget(etiquetaHilos);
    filaHilos->addStretch();
    filaHilos->addWidget(hilos);
    avisoHilos = etiqueta();
    avisoHilos->setObjectName("aviso");
    calculo = etiqueta();
    calculo->setObjectName("mutedSmall");
    detallesPlan = desplegable("detallesPlan", calculo);
    thrLay->addLayout(filaHilos);
    thrLay->addWidget(avisoHilos);
    thrLay->addWidget(detallesPlan, 0, Qt::AlignLeft);
    thrLay->addWidget(calculo);
    p1Lay->addWidget(thrCard);
    p1Lay->addStretch(1);

    auto *scroll1 = new QScrollArea;
    scroll1->setWidgetResizable(true);
    scroll1->setWidget(page1Inner);
    paginas->addWidget(scroll1);

    // ==================== BOTTOM STATUS & PLAY BAR ====================
    auto *bottomBar = new QWidget;
    bottomBar->setObjectName("bottomBar");
    bottomBar->setFixedHeight(60);
    auto *pie = new QHBoxLayout(bottomBar);
    pie->setContentsMargins(20, 10, 20, 10);
    pie->setSpacing(10);

    dotEstado = new QLabel("●");
    dotEstado->setStyleSheet("color: #f59e0b; font-size: 13px;");
    impedimento = etiqueta();
    impedimento->setObjectName("cardSub");

    detener = new QPushButton;
    detener->setObjectName("ghostBtn");
    detener->setCursor(Qt::PointingHandCursor);
    connect(detener, &QPushButton::clicked, this, &Ventana::cancelar);
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, detener, &QPushButton::click);

    principal = new QPushButton;
    principal->setObjectName("principal");
    principal->setCursor(Qt::PointingHandCursor);
    connect(principal, &QPushButton::clicked, this, &Ventana::activar);

    pie->addWidget(dotEstado);
    pie->addWidget(impedimento, 1);
    pie->addWidget(detener);
    pie->addWidget(principal);

    // ==================== ROOT LAYOUT ====================
    auto *topRow = new QHBoxLayout;
    topRow->setContentsMargins(0, 0, 0, 0);
    topRow->setSpacing(0);
    topRow->addWidget(sidebar);
    topRow->addWidget(paginas, 1);

    auto *rootLay = new QVBoxLayout(this);
    rootLay->setContentsMargins(0, 0, 0, 0);
    rootLay->setSpacing(0);
    rootLay->addLayout(topRow, 1);
    rootLay->addWidget(bottomBar);

    connect(&motor, &Motor::mensaje, this, &Ventana::recibir);
    connect(&motor, &Motor::terminado, this, &Ventana::finalizar);
    connect(idioma, &QComboBox::currentIndexChanged, this, [this](int opcion) {
        ajustesLanzador().setValue("idioma", idioma->itemData(opcion));
        cambiarIdioma(opcion);
    });

    aplicarEstilo(tema->currentIndex());
    cambiarPagina(0);
    cambiarIdioma(idioma->currentIndex());
}

void Ventana::aplicarEstilo(int opcionTema)
{
    if (opcionTema == 2) {
        qApp->setStyleSheet({});
        QApplication::setPalette(paletaSistema);
    } else {
        qApp->setStyleSheet(qssTema(opcionTema == 0));
    }
}

void Ventana::cambiarPagina(int idx)
{
    paginas->setCurrentIndex(idx);
    navJogar->setProperty("navActive", idx == 0);
    navSistema->setProperty("navActive", idx == 1);
    for (auto *b : {navJogar, navSistema}) {
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}

QString Ventana::texto(const char *pt, const char *es, const char *en) const
{
    switch (idiomaActual) {
    case Idioma::Pt: return QString::fromUtf8(pt);
    case Idioma::Es: return QString::fromUtf8(es);
    case Idioma::En: return QString::fromUtf8(en);
    }
    return QString::fromUtf8(en);
}

QString Ventana::texto(const char *es, const char *en) const
{
    return texto(es, es, en);
}

QString Ventana::traducirDetalleMotor(QString dato) const
{
    if (idiomaActual == Idioma::Pt) {
        dato.replace("x86-64 Legacy compatible (SSE4.1 / SSE4.2 · sin AVX2/FMA).",
                     "x86-64 Legacy compatível (SSE4.1 / SSE4.2 · sem AVX2/FMA).")
            .replace("x86-64 con AVX2 y FMA.", "x86-64 com AVX2 e FMA.")
            .replace("clang y lld disponibles.", "clang e lld disponíveis.")
            .replace("Compilador incluido.", "Compilador incluído.")
            .replace("BC7 disponible.", "BC7 disponível.")
            .replace("GiB instalados. Se recomiendan 8 GiB.", "GiB instalados (8 GiB recomendados).")
            .replace("GiB libres para datos y caché", "GiB livres para dados e cache")
            .replace("GiB libres para datos", "GiB livres para dados")
            .replace("GiB libres para caché", "GiB livres para cache")
            .replace("Se recomiendan 3 GiB libres.", "3 GiB livres recomendados.");
    } else if (idiomaActual == Idioma::En) {
        dato.replace("x86-64 Legacy compatible (SSE4.1 / SSE4.2 · sin AVX2/FMA).",
                     "Legacy x86-64 compatible (SSE4.1 / SSE4.2 · no AVX2/FMA).")
            .replace("x86-64 con AVX2 y FMA.", "x86-64 with AVX2 and FMA.")
            .replace("clang y lld disponibles.", "clang and lld are available.")
            .replace("Compilador incluido.", "Compiler included.")
            .replace("BC7 disponible.", "BC7 available.")
            .replace("GiB instalados. Se recomiendan 8 GiB.", "GiB installed. 8 GiB recommended.")
            .replace("GiB libres para datos y caché", "GiB free for data and cache")
            .replace("GiB libres para datos", "GiB free for data")
            .replace("GiB libres para caché", "GiB free for cache")
            .replace("Se recomiendan 3 GiB libres.", "3 GiB of free space recommended.");
    }
    return dato;
}

void Ventana::cambiarIdioma(int opcion)
{
    const auto code = idioma->itemData(opcion).toString();
    if (code == "pt") idiomaActual = Idioma::Pt;
    else if (code == "es") idiomaActual = Idioma::Es;
    else if (code == "en") idiomaActual = Idioma::En;
    else idiomaActual = idiomaSistema;

    espanol = (idiomaActual == Idioma::Es);
    qApp->removeTranslator(&controles);
    const auto locale = (code == "sistema") ? QLocale::system()
                        : QLocale(idiomaActual == Idioma::Pt ? QLocale::Portuguese
                                  : (idiomaActual == Idioma::Es ? QLocale::Spanish : QLocale::English));
    setLocale(locale);
    if (controles.load(locale, "qtbase", "_", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        qApp->installTranslator(&controles);
    retraducir();
}

void Ventana::retraducir()
{
    navJogar->setText(texto("▶   Jogar", "▶   Jugar", "▶   Play"));
    configuracion->setText(texto("⚙   Configurações", "⚙   Configuración", "⚙   Settings"));
    mantenimiento->setText(texto("💾  Saves && Cache", "💾  Partidas y Caché", "💾  Saves && Cache"));
    navSistema->setText(texto("🛡  Sistema", "🛡  Sistema", "🛡  System"));
    verRegistro->setText(texto("📄  Logs", "📄  Registros", "📄  Logs"));

    etiquetaTema->setText(texto("Tema", "Tema", "Theme"));
    etiquetaIdioma->setText(texto("Idioma", "Idioma", "Language"));
    idioma->setItemText(0, texto("Sistema (Auto)", "Sistema (Auto)", "System (Auto)"));
    tema->setItemText(0, texto("Reckoning Dark", "Reckoning Oscuro", "Reckoning Dark"));
    tema->setItemText(1, texto("Claro", "Claro", "Light"));
    tema->setItemText(2, texto("Sistema", "Sistema", "System"));

    afiliacion->setText(texto("Baseado em Payback 3 UP · Não afiliado à Apex Designs.",
                              "Basado en Payback 3 UP · No afiliado a Apex Designs.",
                              "Based on Payback 3 UP · Not affiliated with Apex Designs."));

    tituloPaso1->setText(texto("Escolher APK do Payback 3 (Oficial ou Mod)",
                               "Elegir APK de Payback 3 (Oficial o Mod)",
                               "Choose Payback 3 APK (Official or Mod)"));
    descPaso1->setText(texto("Selecione um arquivo .apk, .apks, .xapk ou pasta com splits da versão 3.0.6.",
                             "Elige un archivo .apk, .apks, .xapk o carpeta con splits de la versión 3.0.6.",
                             "Select a .apk, .apks, .xapk file or split APK folder (v3.0.6)."));
    archivo->setText(texto("Escolher APK", "Elegir APK", "Choose APK"));
    carpeta->setText(texto("Pasta", "Carpeta", "Folder"));
    telefono->setText(texto("USB", "USB", "USB"));
    cambiarApk->setText(texto("Trocar APK ▾", "Cambiar APK ▾", "Change APK ▾"));
    cambiarArchivo->setText(texto("Escolher arquivo…", "Elegir archivo…", "Choose file…"));
    cambiarCarpeta->setText(texto("Escolher pasta…", "Elegir carpeta…", "Choose folder…"));
    cambiarTelefono->setText(texto("Importar do celular (ADB)…", "Importar del teléfono (ADB)…", "Import from phone (ADB)…"));

    tituloPaso2->setText(texto("Predefinição Gráfica & Otimização",
                               "Predefinición Gráfica y Optimización",
                               "Graphics & Optimization Preset"));
    descPaso2->setText(texto("Ajusta resolução interna e limite de VRAM para melhor FPS.",
                             "Ajusta resolución interna y límite de VRAM para mejor FPS.",
                             "Tunes internal render resolution and VRAM budget for smooth FPS."));
    predefinicion->setItemText(0, texto("Ultra Desempenho · GPU Legacy (540p)", "Ultra Desempeño · GPU Legacy (540p)", "Ultra Performance · Legacy GPU (540p)"));
    predefinicion->setItemText(1, texto("Equilibrado (720p · 60 FPS)", "Equilibrado (720p · 60 FPS)", "Balanced (720p · 60 FPS)"));
    predefinicion->setItemText(2, texto("Qualidade HD (900p)", "Calidad HD (900p)", "HD Quality (900p)"));
    predefinicion->setItemText(3, texto("Full HD (1080p)", "Full HD (1080p)", "Full HD (1080p)"));
    predefinicion->setItemText(4, texto("Automático (Padrão do jogo)", "Automático (Defecto del juego)", "Automatic (Game default)"));

    tituloPaso3->setText(texto("Recompilação Nativa & Texturas BC7",
                               "Recompilación Nativa y Texturas BC7",
                               "Native Recompilation & BC7 Textures"));

    btnRevisarSys->setText(texto("Revisar", "Revisar", "Review"));
    tituloSistema->setText(texto("Requisitos do Sistema", "Requisitos del Sistema", "System Requirements"));
    descSistema->setText(texto("Compatível com CPUs Legacy x86-64 (SSE4.1+) e GPUs Vulkan com BC7.",
                               "Compatible con CPUs Legacy x86-64 (SSE4.1+) y GPUs Vulkan con BC7.",
                               "Supports Legacy x86-64 CPUs (SSE4.1+) and Vulkan GPUs with BC7."));
    comprobar->setText(texto("Verificar novamente", "Volver a comprobar", "Check again"));
    etiquetaHilos->setText(texto("Threads de compilação:", "Hilos para compilar:", "Compiler threads:"));
    detallesPlan->setText(texto("Detalhes de RAM", "Detalles de RAM", "RAM details"));
    detallesFallo->setText(texto("Ver detalhes do erro", "Ver detalles del error", "View error details"));
    abrirCarpetaRegistro->setText(texto("Abrir pasta dos logs", "Abrir carpeta de registros", "Open logs folder"));
    detener->setText(texto("Cancelar", "Cancelar", "Cancel"));

    actualizarRequisitos();
    actualizar();
}

void Ventana::actualizarRequisitos()
{
    int okCount = 0;
    int failCount = 0;
    QStringList sumParts;

    for (const auto &[id, pt, es, en] : filasRequisitos) {
        const auto &campo = requisitos[id];
        campo.nombre->setText(texto(pt, es, en));
        QString estadoTxt = accion == "requisitos"
            ? texto("Verificando…", "Comprobando…", "Checking…")
            : texto("Aguardando", "Sin comprobar", "Unchecked");
        QString badgeTxt = "•";
        QString badgeCol = "#8c8e9e";
        switch (campo.estado) {
        case EstadoRequisito::Pendiente:
            break;
        case EstadoRequisito::Listo:
            ++okCount;
            badgeTxt = "✓";
            badgeCol = "#22c55e";
            estadoTxt = texto("Pronto", "Listo", "Ready");
            break;
        case EstadoRequisito::Aviso:
            ++okCount;
            badgeTxt = "!";
            badgeCol = "#f59e0b";
            estadoTxt = texto("Aviso", "Aviso", "Warning");
            break;
        case EstadoRequisito::Falta:
            ++failCount;
            badgeTxt = "✕";
            badgeCol = "#ef4444";
            estadoTxt = texto("Falta", "Falta", "Missing");
            break;
        }
        campo.icono->setText(badgeTxt);
        campo.icono->setStyleSheet(QString("color: %1; font-weight: 900; font-size: 14px;").arg(badgeCol));

        QString dato = traducirDetalleMotor(campo.dato);
        if (QLatin1StringView(id) == "disco") {
            for (const auto &elemento : faltantesDisco) {
                const auto falta = elemento.toObject();
                auto destino = falta.value("destino").toString();
                if (idiomaActual == Idioma::Pt)
                    destino.replace("datos y caché", "dados e cache").replace("datos", "dados").replace("caché", "cache");
                else if (idiomaActual == Idioma::En)
                    destino.replace("datos y caché", "data and cache").replace("datos", "data").replace("caché", "cache");
                dato += " " + texto("Faltam %1 MiB para %2.", "Faltan %1 MiB para %2.", "%1 MiB more required for %2.")
                    .arg(QString::number(falta.value("mib").toInteger()), destino);
            }
        }
        if (QLatin1StringView(id) == "cpu" && campo.estado == EstadoRequisito::Falta)
            campo.detalle->setText(texto("Incompatível · Requer x86-64 com SSE4.1 e POPCNT",
                                         "No compatible · Requiere x86-64 con SSE4.1 y POPCNT",
                                         "Unsupported · Requires x86-64 with SSE4.1 and POPCNT"));
        else
            campo.detalle->setText(dato.isEmpty() ? estadoTxt : estadoTxt + " · " + dato);

        if (campo.estado == EstadoRequisito::Listo && (QLatin1StringView(id) == "cpu" || QLatin1StringView(id) == "gpu")) {
            sumParts << (QString(QLatin1StringView(id) == "cpu" ? "CPU ✓" : dato.section("·", 0, 0).trimmed() + " ✓"));
        }
    }

    badgeSistema->setText(failCount > 0 ? QString::number(failCount) : (okCount == 5 ? "✓" : "…"));
    badgeSistema->setProperty("ok", failCount == 0 && okCount == 5);
    badgeSistema->style()->unpolish(badgeSistema);
    badgeSistema->style()->polish(badgeSistema);

    if (failCount > 0) {
        textoResumenSys->setText(texto("🛡  %1 requisito(s) pendente(s) · Clique em Revisar para ver detalhes.",
                                       "🛡  %1 requisito(s) pendiente(s) · Pulsa Revisar para ver detalles.",
                                       "🛡  %1 system requirement(s) need attention · Click Review for details.").arg(failCount));
    } else if (!sumParts.isEmpty()) {
        textoResumenSys->setText("🛡  " + sumParts.join("  ·  ") +
                                 texto("  ·  Pronto para recompilar", "  ·  Listo para recompilar", "  ·  Ready to compile"));
    } else {
        textoResumenSys->setText(texto("🛡  Verificando CPU Legacy, Vulkan BC7, RAM e disco…",
                                       "🛡  Comprobando CPU Legacy, Vulkan BC7, RAM y disco…",
                                       "🛡  Checking Legacy CPU, Vulkan BC7, RAM and disk…"));
    }

    actualizarHilos();
    auto detallePlan = planMotor.value("detalle").toString();
    detallesPlan->setVisible(!detallePlan.isEmpty());
    if (idiomaActual == Idioma::Pt) {
        detallePlan.replace("Hay ", "Há ")
            .replace("MiB de RAM disponibles.", "MiB de RAM disponíveis.")
            .replace("El valor automático calcula 600 MiB por tarea y un margen de 1024 MiB para el sistema.",
                     "O automático calcula 600 MiB por tarefa e reserva 1024 MiB para o sistema.")
            .replace("En equipos de hasta 8 GiB usa como máximo 3 tareas.",
                     "Em PCs com até 8 GiB usa no máximo 3 tarefas.");
    } else if (idiomaActual == Idioma::En) {
        detallePlan.replace("Hay ", "There are ")
            .replace("MiB de RAM disponibles.", "MiB of RAM available.")
            .replace("El valor automático calcula 600 MiB por tarea y un margen de 1024 MiB para el sistema.",
                     "The automatic value allows 600 MiB per job and reserves 1024 MiB for the system.")
            .replace("En equipos de hasta 8 GiB usa como máximo 3 tareas.",
                     "On systems with up to 8 GiB it uses at most 3 jobs.");
    }
    calculo->setText(detallePlan);
    calculo->setVisible(!detallePlan.isEmpty() && detallesPlan->isChecked());
}

void Ventana::actualizarHilos()
{
    const int total = planMotor.value("hilos").toInt(qMax(QThread::idealThreadCount(), 1));
    const int automatico = planMotor.value("automatico").toInt();
    const int elegidos = qMin(trabajos, total);
    if (trabajos)
        qputenv("PB3_TRABAJOS", QByteArray::number(trabajos));
    else
        qunsetenv("PB3_TRABAJOS");

    hilos->clear();
    hilos->addItem(automatico ? texto("Automático (%1 de %2)", "Automático (%1 de %2)", "Automatic (%1 of %2)").arg(automatico).arg(total)
                              : texto("Automático", "Automático", "Automatic"));
    for (int n = 1; n <= total; ++n)
        hilos->addItem(n == total ? texto("%1 (todos)", "%1 (todos)", "%1 (all)").arg(n) : QString::number(n));
    hilos->setCurrentIndex(elegidos);

    const int caben = qMax(planMotor.value("tareas_ram").toInt(), automatico);
    avisoHilos->setText(texto("Com a RAM livre cabem ~%1 tarefas por vez. Com %2 o PC pode travar.",
                              "Con la RAM libre caben unas %1 tareas a la vez. Con %2 el equipo puede quedarse sin memoria.",
                              "Free RAM fits about %1 jobs at once. With %2 the system may run out of memory.")
                            .arg(caben).arg(elegidos));
    avisoHilos->setVisible(caben && elegidos > caben);
}

bool Ventana::eventFilter(QObject *objeto, QEvent *evento)
{
    if ((objeto == hilos || objeto == predefinicion) && evento->type() == QEvent::Wheel) {
        evento->ignore();
        return true;
    }
    return QWidget::eventFilter(objeto, evento);
}

bool Ventana::compilandoGpu() const
{
    return actividad.value("id") == "conversor";
}

QString Ventana::textoActividad() const
{
    if (cancelando && esImportacion(accion))
        return texto("Descartando cópia temporária…", "Eliminando la copia temporal…", "Discarding the temporary copy…");
    if (cancelando)
        return texto("Salvando etapas concluídas…", "Guardando las etapas terminadas…", "Keeping the completed steps…");
    if (actividad.isEmpty())
        return texto("Iniciando…", "Iniciando…", "Starting…");

    const auto avisoGpu = texto("Compilando o conversor de texturas para sua GPU. Pode levar alguns minutos.",
                                "Compilando el conversor de texturas para tu GPU. Puede tardar varios minutos.",
                                "Compiling the texture converter for your GPU. This can take several minutes.");
    auto detalleMotor = actividad.value("detalle").toString();
    if (actividad.value("tipo") == "progreso") {
        if (idiomaActual == Idioma::En)
            detalleMotor.replace(" de ", " of ").replace(" texturas", " textures");
        return compilandoGpu() ? avisoGpu + " " + detalleMotor : detalleMotor;
    }
    const QHash<QString, QString> etapas{
        {"verificar", texto("Verificando os APKs…", "Verificando los APK…", "Checking the APKs…")},
        {"requisitos", texto("Verificando requisitos…", "Comprobando los requisitos…", "Checking requirements…")},
        {"extraer", texto("Extraindo arquivos do jogo…", "Extrayendo el juego…", "Extracting the game…")},
        {"generar", texto("Traduzindo ARM64 para C++ nativo…", "Generando el C++…", "Generating native C++…")},
        {"compilar", texto("Compilando binário nativo x86-64…", "Recompilando el juego…", "Recompiling the game…")},
        {"enlazar", texto("Linkando libpb3.so…", "Enlazando el juego…", "Linking the game…")},
        {"texturas", texto("Convertendo texturas ASTC para BC7…", "Convirtiendo texturas a BC7…", "Converting textures to BC7…")},
        {"conversor", avisoGpu},
        {"jugar", texto("Iniciando Payback 3…", "Abriendo el juego…", "Starting Payback 3…")},
        {"adb-detectar", texto("Procurando celular via ADB…", "Buscando el teléfono con ADB…", "Looking for the phone with ADB…")},
        {"adb-descargar", texto("Baixando ADB do Google…", "Descargando ADB de Google…", "Downloading ADB from Google…")},
        {"adb-autorizar", texto("Desbloqueie o celular e aceite a depuração USB…", "Desbloquea el teléfono y acepta la depuración USB…", "Unlock your phone and allow USB debugging…")},
        {"adb-copiar", texto("Copiando e verificando APKs do celular…", "Copiando y verificando los APK del teléfono…", "Copying and verifying the phone APKs…")},
    };
    return etapas.value(actividad.value("id").toString(), detalleMotor);
}

QString Ventana::textoError() const
{
    if (codigoJuego)
        return texto("O jogo fechou inesperadamente", "El juego se cerró inesperadamente", "The game closed unexpectedly");
    switch (fallo) {
    case Fallo::Motor:
        return texto("Não foi possível iniciar o motor. %1", "No se pudo iniciar el motor. %1", "Could not start the engine. %1").arg(mensajeMotor);
    case Fallo::Protocolo:
        return texto("O motor enviou uma resposta inválida.", "El motor envió un mensaje inválido o incompleto.", "The engine sent an invalid or incomplete message.");
    case Fallo::Interrupcion:
        return texto("O motor fechou inesperadamente. Tente novamente.", "El motor se cerró inesperadamente. Puedes volver a intentarlo.", "The engine exited unexpectedly. You can try again.");
    case Fallo::Operacion:
        return texto("A operação terminou com código %1.", "La operación terminó con el código %1.", "The operation ended with code %1.").arg(resultado);
    case Fallo::Ninguno:
        return mensajeMotor;
    }
    return {};
}

void Ventana::limpiarAvisos()
{
    fallo = Fallo::Ninguno;
    mensajeMotor.clear();
    idError.clear();
    registroJuego.clear();
    codigoJuego.reset();
    cancelada = false;
    importacionCancelada = false;
    detallesFallo->setChecked(false);
}

void Ventana::actualizar()
{
    const auto fase = estado.value("fase").toString();
    const auto ruta = rutaNueva.isEmpty() ? estado.value("ruta").toString() : rutaNueva;
    const bool reposo = accion.isEmpty();
    const bool preparando = accion == "preparar";
    const bool importando = esImportacion(accion);
    const bool preparandoGpu = accion == "jugar" && compilandoGpu();
    const bool operacionCancelable = preparando || importando || preparandoGpu;
    const bool lista = fase == "lista" && rutaNueva.isEmpty();
    const bool continuar = fase == "pendiente" && rutaNueva.isEmpty();
    const bool desdeTelefono = continuar && estado.value("adb").toBool();
    const bool esMod = estado.value("mod").toBool(false);

    if (preparando || preparandoGpu) {
        titulo->setText(cancelando ? texto("Cancelando preparação…", "Cancelando preparación…", "Cancelling preparation…")
                                   : texto("Preparando Payback 3", "Preparando el juego", "Preparing Payback 3"));
    } else if (importando) {
        titulo->setText(cancelando ? texto("Cancelando importação…", "Cancelando importación…", "Cancelling import…")
                                   : texto("Importando do celular", "Importando del teléfono", "Importing from phone"));
    } else if (accion == "requisitos") {
        titulo->setText(texto("Verificando seu PC…", "Comprobando el equipo…", "Checking your system…"));
    } else if (accion == "jugar") {
        titulo->setText(texto("Payback 3 em execução", "Juego abierto", "Payback 3 running"));
    } else if (reposo) {
        if (lista) {
            titulo->setText(texto("Pronto para jogar", "Listo para jugar", "Ready to play"));
            detalle->setText(
                esMod
                    ? texto("Payback 3 %1 (APK Modificado) compilado nativamente e pronto neste PC.",
                            "Payback 3 %1 (APK Modificado) compilado y listo en este equipo.",
                            "Payback 3 %1 (Modded APK) compiled natively and ready on this PC.").arg(estado.value("version").toString())
                    : texto("Payback 3 %1 (APK Oficial) compilado nativamente e pronto neste PC.",
                            "Payback 3 %1 (APK Oficial) compilado y listo en este equipo.",
                            "Payback 3 %1 (Official APK) compiled natively and ready on this PC.").arg(estado.value("version").toString()));
        } else if (!ruta.isEmpty() || continuar) {
            titulo->setText(texto("Configurar Reckoning", "Configurar Reckoning", "Set up Reckoning"));
            detalle->setText(texto("Tudo pronto para traduzir o APK para nativo x86-64 e gerar texturas BC7.",
                                   "Todo listo para traducir el APK a nativo x86-64 y generar texturas BC7.",
                                   "Ready to translate your APK to native x86-64 and build BC7 textures."));
        } else {
            titulo->setText(texto("Configurar Reckoning", "Configurar Reckoning", "Set up Reckoning"));
            detalle->setText(texto("Escolha seu APK oficial ou modificado (3.0.6) para começar.",
                                   "Elige tu APK oficial o modificado (3.0.6) para comenzar.",
                                   "Choose your official or modded Payback 3 (3.0.6) APK to get started."));
        }
    } else {
        titulo->setText(texto("Atualizando…", "Actualizando…", "Updating…"));
    }
    if (!reposo)
        detalle->setText(textoActividad());

    // Step 1 badge & text
    if (lista || !ruta.isEmpty() || continuar) {
        setStepState(badgePaso1, "done", "✓");
        tituloPaso1->setObjectName("cardTitle");
    } else {
        setStepState(badgePaso1, "active", "1");
        tituloPaso1->setObjectName("cardTitleAccent");
    }
    tituloPaso1->style()->unpolish(tituloPaso1);
    tituloPaso1->style()->polish(tituloPaso1);

    // Step 3 badge & live status text
    if (lista) {
        setStepState(badgePaso3, "done", "✓");
        descPaso3->setText(texto("Binário nativo x86-64 e cache de texturas BC7 prontos.",
                                 "Binario nativo x86-64 y caché de texturas BC7 listos.",
                                 "Native x86-64 binary and BC7 texture cache ready."));
    } else if (preparando || preparandoGpu) {
        setStepState(badgePaso3, "active", "3");
        descPaso3->setText(textoActividad());
    } else if (continuar) {
        setStepState(badgePaso3, "active", "3");
        descPaso3->setText(texto("Preparação pausada — clique em Retomar para continuar de onde parou.",
                                 "Preparación pendiente — pulsa Reanudar para seguir donde quedó.",
                                 "Preparation pending — click Resume to continue from the last saved step."));
    } else {
        setStepState(badgePaso3, "pending", "3");
        descPaso3->setText(texto("Traduz o jogo para C++ nativo uma única vez e converte ASTC para BC7.",
                                 "Traduce el juego a C++ nativo una sola vez y convierte ASTC a BC7.",
                                 "Translates the game to native C++ once and converts ASTC textures to BC7."));
    }

    QStringList admitidas;
    for (const auto &admitida : estado.value("admitidas").toArray())
        admitidas << admitida.toString();
    const auto verPort = estado.value("port").toString("0.8.5");
    version->setText(QString("v%1  ·  Payback 3 %2").arg(verPort, admitidas.isEmpty() ? "3.0.6" : admitidas.join(", ")));

    seleccion->setText(ruta.isEmpty() ? QString()
        : (esMod && lista ? QString("MOD  ·  ") + ruta : ruta));
    seleccion->setVisible(!ruta.isEmpty());

    error->setText(textoError());
    const bool hayError = reposo && !error->text().isEmpty();
    cardError->setVisible(hayError);
    const bool cierreJuego = reposo && codigoJuego.has_value();
    if (cierreJuego) {
        auto datos = texto("Código de saída: %1", "Código de salida: %1", "Exit code: %1").arg(*codigoJuego);
        if (!registroJuego.isEmpty())
            datos += texto("\nLog: %1", "\nRegistro: %1", "\nLog: %1").arg(registroJuego);
        datosFallo->setText(datos);
        abrirCarpetaRegistro->setVisible(!registroJuego.isEmpty());
    }
    detallesFallo->setVisible(cierreJuego);
    panelFallo->setVisible(cierreJuego && detallesFallo->isChecked());

    nota->setText(importacionCancelada
        ? texto("Importação cancelada.", "Importación cancelada.", "Import cancelled.")
        : texto("Preparação cancelada. O progresso salvo será aproveitado ao retomar.",
                "Preparación cancelada. Puedes reanudarla cuando quieras.",
                "Preparation cancelled. Completed steps are kept when you resume."));
    nota->setVisible(cancelada || importacionCancelada);

    archivo->setEnabled(reposo);
    carpeta->setEnabled(reposo);
    telefono->setEnabled(reposo);
    telefono->setVisible(!lista);
    archivo->setVisible(!lista);
    carpeta->setVisible(!lista);
    cambiarApk->setVisible(lista);
    cambiarApk->setEnabled(reposo);
    configuracion->setEnabled(reposo);
    mantenimiento->setEnabled(reposo);
    comprobar->setEnabled(reposo);
    predefinicion->setEnabled(reposo);
    hilos->setEnabled(reposo);
    avance->setVisible(operacionCancelable);
    detener->setVisible(operacionCancelable);
    detener->setEnabled(operacionCancelable && !cancelando);
    verRegistro->setEnabled(!registro.isEmpty());

    principal->setText(lista
        ? texto("▶   Jogar", "▶   Jugar", "▶   Play")
        : (continuar && !desdeTelefono
           ? texto("▶   Retomar", "▶   Reanudar", "▶   Resume")
           : texto("⚡  Preparar", "⚡  Preparar", "⚡  Prepare")));

    const bool cpuIncompatible = requisitos["cpu"].estado == EstadoRequisito::Falta;
    QStringList faltantes;
    for (const auto &[id, pt, es, en] : filasRequisitos) {
        const auto clave = QString::fromLatin1(id);
        if (lista && clave != "cpu" && clave != "gpu")
            continue;
        const auto st = requisitos[clave].estado;
        if ((st == EstadoRequisito::Falta || st == EstadoRequisito::Pendiente) && (clave != "cpu" || !cpuIncompatible))
            faltantes << texto(pt, es, en);
    }
    const bool faltaRuta = !lista && !continuar && ruta.isEmpty();
    principal->setEnabled(reposo && comprobado && faltantes.isEmpty() && !cpuIncompatible && !faltaRuta);

    // Bottom status dot + text (VODKA style!)
    if (!reposo) {
        dotEstado->setStyleSheet("color: #ff6b1a; font-size: 13px;");
        impedimento->setText(textoActividad());
    } else if (hayError) {
        dotEstado->setStyleSheet("color: #ef4444; font-size: 13px;");
        impedimento->setText(texto("Verifique o erro acima ou abra os Logs.", "Revisa el error o abre los registros.", "Check the error above or open Logs."));
    } else if (lista && principal->isEnabled()) {
        dotEstado->setStyleSheet("color: #22c55e; font-size: 13px;");
        impedimento->setText(esMod
            ? texto("Pronto para jogar · APK Modificado 3.0.6", "Listo para jugar · APK Modificado 3.0.6", "Ready to play · Modded 3.0.6 APK")
            : texto("Pronto para jogar · APK Oficial 3.0.6", "Listo para jugar · APK Oficial 3.0.6", "Ready to play · Official 3.0.6 APK"));
    } else if (principal->isEnabled()) {
        dotEstado->setStyleSheet("color: #ff6b1a; font-size: 13px;");
        impedimento->setText(texto("Tudo verificado — clique em Preparar para iniciar.", "Todo listo — pulsa Preparar para empezar.", "All checks passed — click Prepare to begin."));
    } else {
        dotEstado->setStyleSheet("color: #f59e0b; font-size: 13px;");
        QStringList motivos;
        if (!comprobado)
            motivos << texto("Verifique os requisitos do sistema.", "Vuelve a comprobar los requisitos.", "Check system requirements again.");
        if (cpuIncompatible)
            motivos << texto("Processador incompatível.", "Procesador no compatible.", "Unsupported processor.");
        if (comprobado && !faltantes.isEmpty() && !cpuIncompatible)
            motivos << texto("Pendente: %1.", "Falta resolver: %1.", "Resolve: %1.").arg(faltantes.join(", "));
        if (faltaRuta)
            motivos << texto("Escolha um APK (oficial ou mod) para começar.", "Elige un archivo o carpeta de APK para empezar.", "Finish setup by choosing an APK to play.");
        impedimento->setText(motivos.join(' '));
    }
    impedimento->setVisible(true);
}

void Ventana::elegir(bool esCarpeta)
{
    auto *dialogo = new QFileDialog(this,
        esCarpeta ? texto("Escolha a pasta dos APKs", "Elige la carpeta de los APK", "Choose the APK folder")
                  : texto("Escolha o APK do Payback 3", "Elige el APK de Payback 3", "Choose the Payback 3 APK"),
        ultimaCarpeta);
    dialogo->setAttribute(Qt::WA_DeleteOnClose);
    dialogo->setOption(QFileDialog::DontUseNativeDialog);
    dialogo->setFileMode(esCarpeta ? QFileDialog::Directory : QFileDialog::ExistingFile);
    dialogo->setOption(QFileDialog::ShowDirsOnly, esCarpeta);
    if (!esCarpeta)
        dialogo->setNameFilter(texto("Arquivos APK (*.apk *.apks *.xapk)", "Archivos APK (*.apk *.apks *.xapk)", "APK files (*.apk *.apks *.xapk)"));
    dialogo->setLabelText(QFileDialog::Accept, texto("Escolher", "Elegir", "Choose"));
    dialogo->setLabelText(QFileDialog::Reject, texto("Cancelar", "Cancelar", "Cancel"));
    connect(dialogo, &QFileDialog::fileSelected, this, [this](const QString &ruta) {
        rutaNueva = ruta;
        ultimaCarpeta = QFileInfo(ruta).absolutePath();
        iniciar("requisitos", rutaNueva);
    });
    dialogo->open();
}

void Ventana::arrancar()
{
    iniciar("requisitos", rutaNueva);
}

void Ventana::activar()
{
    if (estado.value("fase") == "lista" && rutaNueva.isEmpty())
        iniciar("jugar");
    else
        iniciar("preparar", rutaNueva);
}

void Ventana::iniciar(const QString &operacion, const QString &ruta)
{
    if (!accion.isEmpty())
        return;
    accion = operacion;
    resultado = -1;
    actividad = {};
    if (accion != "estado")
        limpiarAvisos();
    if (accion == "requisitos") {
        comprobado = false;
        for (auto &campo : requisitos) {
            campo.estado = EstadoRequisito::Pendiente;
            campo.dato.clear();
        }
        planMotor = {};
        faltantesDisco = {};
        actualizarRequisitos();
    }
    avance->setRange(0, 0);
    actualizar();
    if (accion == "preparar" || esImportacion(accion)) {
        cambiarPagina(0);
        detener->setFocus();
    }
    motor.iniciar(accion, ruta);
}

void Ventana::recibir(const QJsonObject &datos)
{
    const auto tipo = datos.value("tipo").toString();
    const auto id = datos.value("id").toString();
    const auto textoMotor = datos.value("detalle").toString();
    if (tipo == "estado" || tipo == "fin" || tipo == "error") {
        const auto rutaRegistro = datos.value("registro").toString();
        if (!rutaRegistro.isEmpty())
            registro = rutaRegistro;
    }
    if (tipo == "estado" || tipo == "fin") {
        estado = datos;
        if (tipo == "fin")
            resultado = datos.value("codigo").toInt();
    } else if (tipo == "requisito") {
        if (auto campo = requisitos.find(id); campo != requisitos.end()) {
            campo->dato = textoMotor;
            campo->estado = datos.value("ok").toBool() ? EstadoRequisito::Listo : EstadoRequisito::Falta;
            if (id == "disco") {
                faltantesDisco = datos.value("faltantes").toArray();
                if (campo->estado == EstadoRequisito::Listo && datos.value("aviso").toBool())
                    campo->estado = EstadoRequisito::Aviso;
            }
            if (campo->estado == EstadoRequisito::Listo && id == "ram") {
                static const QRegularExpression capacidad(R"((\d+\.\d+) GiB (?:instalados|libres))");
                auto valores = capacidad.globalMatch(textoMotor);
                while (valores.hasNext()) {
                    if (valores.next().captured(1).toDouble() < 8.0) {
                        campo->estado = EstadoRequisito::Aviso;
                        break;
                    }
                }
            }
            actualizarRequisitos();
        }
    } else if (tipo == "plan") {
        planMotor = datos;
        actualizarRequisitos();
    } else if (tipo == "etapa") {
        if (id == "verificar" && !rutaNueva.isEmpty())
            estado.insert("ruta", std::exchange(rutaNueva, {}));
        if (!cancelando) {
            actividad = datos;
            avance->setRange(0, 0);
        }
    } else if (tipo == "progreso" && !cancelando) {
        const bool sinTotal = datos.value("total").isNull();
        const auto total = datos.value("total").toInteger();
        const auto hecho = datos.value("hecho").toInteger();
        const auto fraccion = total > 0 ? double(qMin(hecho, total)) / double(total) : 1.0;
        avance->setRange(0, sinTotal ? 0 : 100);
        avance->setValue(qRound(100 * fraccion));
        if (!textoMotor.isEmpty())
            actividad = datos;
    } else if (tipo == "error") {
        idError = id;
        mensajeMotor = textoMotor.section('\n', 0, 0);
        if (accion == "jugar") {
            static const QRegularExpression formato(R"(^El juego se ha cerrado con un error \((-?\d+)\)\. Registro: )");
            const auto cierre = formato.match(mensajeMotor);
            if (cierre.hasMatch()) {
                codigoJuego = cierre.captured(1).toInt();
                registroJuego = datos.value("registro").toString();
            }
        }
    }
    actualizar();
}

void Ventana::finalizar(Motor::Salida salida, const QString &detalleMotor)
{
    const auto operacion = std::exchange(accion, {});
    const bool pedido = std::exchange(cancelando, false);
    if (cerrando) {
        close();
        return;
    }

    if (!codigoJuego) {
        if (salida == Motor::Salida::NoInicia) {
            fallo = Fallo::Motor;
            mensajeMotor = detalleMotor;
        } else if (salida == Motor::Salida::Protocolo) {
            fallo = Fallo::Protocolo;
        } else if (salida == Motor::Salida::Interrumpida && mensajeMotor.isEmpty()) {
            fallo = Fallo::Interrupcion;
        } else if (salida == Motor::Salida::Normal && pedido && resultado == 130) {
            importacionCancelada = esImportacion(operacion);
            cancelada = !importacionCancelada;
        } else if (salida == Motor::Salida::Normal && resultado != 0 && mensajeMotor.isEmpty()) {
            fallo = Fallo::Operacion;
        }
    }

    if (operacion == "requisitos") {
        comprobado = salida == Motor::Salida::Normal && resultado == 0;
        actualizarRequisitos();
    }
    if (esImportacion(operacion) && salida == Motor::Salida::Normal && resultado == 0) {
        rutaNueva.clear();
        arrancar();
        return;
    }
    if ((operacion == "preparar" || operacion == "jugar" || esImportacion(operacion)) &&
        (salida == Motor::Salida::Protocolo || salida == Motor::Salida::Interrumpida)) {
        iniciar("estado");
        return;
    }
    actualizar();
    if (principal->isEnabled())
        principal->setFocus();
    if (operacion == "adb-importar" && idError == "adb_descargable")
        ofrecerAdb();
    if (idError == "conversor")
        ofrecerConversor(operacion);
}

void Ventana::ofrecerConversor(const QString &operacion)
{
    auto *dialogo = new QMessageBox(QMessageBox::Warning,
        texto("Conversor de texturas", "Conversor de texturas", "Texture converter"),
        texto("Não foi possível compilar o conversor de texturas para sua GPU.",
              "No se pudo compilar el conversor de texturas para tu GPU.",
              "Could not compile the texture converter for your GPU."),
        QMessageBox::Cancel, this);
    dialogo->setObjectName("ofrecerConversor");
    dialogo->setAttribute(Qt::WA_DeleteOnClose);
    dialogo->setTextFormat(Qt::PlainText);
    dialogo->setInformativeText(mensajeMotor + "\n\n" + texto(
        "Se abrir o jogo assim, algumas texturas podem demorar mais para carregar.",
        "Si abres el juego así, puede haber texturas incompletas o una pausa larga al cargar.",
        "If you open the game anyway, textures may be incomplete or loading may pause for a long time."));
    auto *reintentar = dialogo->addButton(texto("Tentar novamente", "Reintentar", "Retry"), QMessageBox::AcceptRole);
    auto *abrir = dialogo->addButton(texto("Abrir mesmo assim", "Abrir de todos modos", "Open anyway"), QMessageBox::DestructiveRole);
    dialogo->button(QMessageBox::Cancel)->setText(texto("Cancelar", "Cancelar", "Cancel"));
    dialogo->setDefaultButton(reintentar);
    connect(reintentar, &QPushButton::clicked, this, [this, operacion] { iniciar(operacion); });
    connect(abrir, &QPushButton::clicked, this, [this] { iniciar("jugar", "sin-conversor"); });
    dialogo->open();
}

void Ventana::ofrecerAdb()
{
    auto *dialogo = new QMessageBox(QMessageBox::Question,
        texto("Importar do celular", "Importar del teléfono", "Import from phone"),
        texto("Copiar o jogo via USB precisa do ADB (ferramenta gratuita do Google, 8 MB). Baixar agora?",
              "Para copiar el juego por USB hace falta ADB, una herramienta gratuita de Google. ¿Descargarla ahora? Son 8 MB.",
              "Copying the game over USB needs ADB, a free tool from Google. Download it now? It is 8 MB."),
        QMessageBox::Cancel, this);
    dialogo->setObjectName("ofrecerAdb");
    dialogo->setAttribute(Qt::WA_DeleteOnClose);
    dialogo->setTextFormat(Qt::RichText);
    dialogo->setInformativeText(texto(
        "Baixado de dl.google.com. Ao baixar você aceita a <a href=\"%1\">licença do Android SDK</a>.",
        "Se baja de dl.google.com. Al descargarla aceptas la <a href=\"%1\">licencia del SDK de Android</a>.",
        "It comes from dl.google.com. By downloading it you accept the <a href=\"%1\">Android SDK license</a>.")
            .arg("https://developer.android.com/studio/terms"));
    auto *descargar = dialogo->addButton(texto("Baixar", "Descargar", "Download"), QMessageBox::AcceptRole);
    dialogo->button(QMessageBox::Cancel)->setText(texto("Cancelar", "Cancelar", "Cancel"));
    dialogo->setDefaultButton(descargar);
    connect(descargar, &QPushButton::clicked, this, [this] { iniciar("adb-instalar"); });
    dialogo->open();
}

void Ventana::cancelar()
{
    if (accion.isEmpty() || cancelando)
        return;
    cancelando = true;
    avance->setRange(0, 0);
    actualizar();
    motor.cancelar();
}

void Ventana::closeEvent(QCloseEvent *evento)
{
    if (accion.isEmpty()) {
        evento->accept();
        emit cerrada();
        return;
    }
    evento->ignore();
    cerrando = true;
    if (accion == "jugar" && !compilandoGpu())
        hide();
    else
        cancelar();
}

void Ventana::abrirRegistro()
{
    auto *dialogo = new QDialog(this);
    dialogo->setAttribute(Qt::WA_DeleteOnClose);
    dialogo->setWindowTitle(texto("Log do Reckoning Launcher", "Registro de fallos", "Reckoning Launcher Log"));
    dialogo->resize(680, 460);
    auto *direccion = etiqueta(registro);
    direccion->setObjectName("mutedSmall");
    direccion->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    auto *cuerpo = new QPlainTextEdit(texto("Lendo log…", "Leyendo registro…", "Reading log…"));
    cuerpo->setReadOnly(true);
    auto *botones = new QDialogButtonBox;
    botones->addButton(texto("Fechar", "Cerrar", "Close"), QDialogButtonBox::RejectRole);
    connect(botones, &QDialogButtonBox::rejected, dialogo, &QDialog::close);
    auto *layout = new QVBoxLayout(dialogo);
    layout->addWidget(direccion);
    layout->addWidget(cuerpo, 1);
    layout->addWidget(botones);
    auto *lectura = new QFutureWatcher<std::optional<ColaRegistro>>(dialogo);
    connect(lectura, &QFutureWatcherBase::finished, dialogo, [this, lectura, cuerpo] {
        const auto cola = lectura->result();
        if (!cola)
            cuerpo->setPlainText(texto("Não foi possível abrir o log.", "No se pudo abrir el registro.", "Could not open the log."));
        else
            cuerpo->setPlainText((cola->truncado ? texto("Últimos 64 KiB do log.\n\n", "Últimos 64 KiB del registro.\n\n", "Last 64 KiB of the log.\n\n")
                                               : QString()) + cola->datos);
    });
    lectura->setFuture(QtConcurrent::run(leerRegistro, registro));
    dialogo->open();
}
