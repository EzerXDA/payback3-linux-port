#pragma once

#include "motor.hpp"

#include <QHash>
#include <QJsonArray>
#include <QPalette>
#include <QTranslator>
#include <QWidget>

#include <optional>

class QAction;
class QCloseEvent;
class QComboBox;
class QFrame;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QToolButton;

class Ventana : public QWidget {
    Q_OBJECT

public:
    Ventana(ComandoMotor comando, const QString &ruta, bool espanolSistema);
    void arrancar();

signals:
    void cerrada();

protected:
    void closeEvent(QCloseEvent *evento) override;
    bool eventFilter(QObject *objeto, QEvent *evento) override;

private:
    enum class Idioma { Pt, Es, En };
    enum class EstadoRequisito { Pendiente, Listo, Aviso, Falta };
    enum class Fallo { Ninguno, Motor, Protocolo, Interrupcion, Operacion };

    struct Requisito {
        QLabel *nombre;
        QLabel *icono;
        QLabel *detalle;
        EstadoRequisito estado = EstadoRequisito::Pendiente;
        QString dato;
    };

    QString texto(const char *pt, const char *es, const char *en) const;
    QString texto(const char *es, const char *en) const;
    QString traducirDetalleMotor(QString dato) const;
    QString textoActividad() const;
    bool compilandoGpu() const;
    QString textoError() const;
    void aplicarEstilo(int opcionTema);
    void cambiarIdioma(int opcion);
    void cambiarPagina(int idx);
    void retraducir();
    void limpiarAvisos();
    void actualizarRequisitos();
    void actualizarHilos();
    void actualizar();
    void elegir(bool carpeta);
    void activar();
    void iniciar(const QString &operacion, const QString &ruta = {});
    void recibir(const QJsonObject &datos);
    void finalizar(Motor::Salida salida, const QString &detalle);
    void cancelar();
    void abrirRegistro();
    void ofrecerAdb();
    void ofrecerConversor(const QString &operacion);

    const ComandoMotor comando;
    Motor motor;
    const bool espanolSistema;
    const Idioma idiomaSistema;
    Idioma idiomaActual;
    bool espanol;
    QTranslator controles;
    const QPalette paletaSistema;
    QJsonObject estado;
    QJsonObject actividad;
    QJsonArray faltantesDisco;
    QHash<QString, Requisito> requisitos;
    QString accion;
    QString rutaNueva;
    QString ultimaCarpeta;
    Fallo fallo = Fallo::Ninguno;
    QString mensajeMotor;
    QString idError;
    QJsonObject planMotor;
    int trabajos = 0;
    QString registro;
    QString registroJuego;
    std::optional<int> codigoJuego;
    int resultado = -1;
    bool cancelada = false;
    bool importacionCancelada = false;
    bool comprobado = false;
    bool cancelando = false;
    bool cerrando = false;

    // Sidebar navigation
    QLabel *badgeEdicion;
    QPushButton *navJogar;
    QPushButton *navSistema;
    QLabel *badgeSistema;
    QPushButton *configuracion;
    QPushButton *mantenimiento;
    QPushButton *verRegistro;
    QComboBox *tema;
    QComboBox *idioma;
    QLabel *etiquetaTema;
    QLabel *etiquetaIdioma;
    QLabel *version;
    QLabel *afiliacion;

    // Stacked pages
    QStackedWidget *paginas;
    QScrollArea *scroll;

    // Page 0: VODKA-style numbered setup cards
    QLabel *titulo;
    QLabel *detalle;
    QLabel *badgePaso1;
    QLabel *tituloPaso1;
    QLabel *descPaso1;
    QLabel *seleccion;
    QPushButton *archivo;
    QPushButton *carpeta;
    QPushButton *telefono;
    QToolButton *cambiarApk;
    QAction *cambiarArchivo;
    QAction *cambiarCarpeta;
    QAction *cambiarTelefono;

    QLabel *badgePaso2;
    QLabel *tituloPaso2;
    QLabel *descPaso2;
    QComboBox *predefinicion;

    QLabel *badgePaso3;
    QLabel *tituloPaso3;
    QLabel *descPaso3;
    QProgressBar *avance;

    QFrame *cardResumenSys;
    QLabel *textoResumenSys;
    QPushButton *btnRevisarSys;

    QFrame *cardError;
    QLabel *error;
    QWidget *panelFallo;
    QLabel *datosFallo;
    QToolButton *detallesFallo;
    QPushButton *abrirCarpetaRegistro;
    QLabel *nota;

    // Page 1: System & Hardware requirements
    QLabel *tituloSistema;
    QLabel *descSistema;
    QComboBox *hilos;
    QLabel *etiquetaHilos;
    QLabel *avisoHilos;
    QLabel *calculo;
    QToolButton *detallesPlan;
    QPushButton *comprobar;

    // Bottom status + Play bar
    QLabel *dotEstado;
    QLabel *impedimento;
    QPushButton *detener;
    QPushButton *principal;
};
