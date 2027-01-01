#include "ventana.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QLocale>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("Reckoning Launcher");
    app.setDesktopFileName("reckoning-launcher");
    app.setStyle("Fusion");
    app.setQuitOnLastWindowClosed(false);

    const auto lang = QLocale::system().language();
    const bool pt = (lang == QLocale::Portuguese);
    const bool es = (lang == QLocale::Spanish);
    QCommandLineParser argumentos;
    argumentos.addHelpOption();
    argumentos.addOption({"motor",
                          pt ? "Caminho para o motor do launcher."
                             : (es ? "Ruta al motor del lanzador." : "Path to the launcher engine."),
                          "path"});
    argumentos.addPositionalArgument("APK",
                                     pt ? "Arquivo ou pasta de APK."
                                        : (es ? "Archivo o carpeta de APK." : "APK file or folder."),
                                     "[APK]");
    argumentos.process(app);
    ComandoMotor motor{argumentos.value("motor"), {}};
#ifdef Q_OS_WIN
    if (motor.ejecutable.isEmpty()) {
        const QDir carpeta(QCoreApplication::applicationDirPath());
        motor = {carpeta.filePath("python/python.exe"), {"-I", "-X", "utf8", carpeta.filePath("motor/bin/payback3-up")}};
    }
#endif
    if (motor.ejecutable.isEmpty() || argumentos.positionalArguments().size() > 1)
        argumentos.showHelp(2);
    Ventana ventana(motor, argumentos.positionalArguments().value(0), es);
    QObject::connect(&ventana, &Ventana::cerrada, &app, &QApplication::quit);
    ventana.show();
    ventana.arrancar();
    return app.exec();
}
