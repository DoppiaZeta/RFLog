TEMPLATE = app
TARGET = RFLog
INCLUDEPATH += .

# per compilare sta roba:
# sudo apt-get install build-essential qt6-base-dev qt6-base-dev-tools libqt6sql6-sqlite

# Aggiungi i moduli necessari
QT += core gui widgets sql concurrent

win32:LIBS += -lodbc32

# Input
HEADERS += databasemanager.h geoconversione.h geodb.h mainwindow.h mappa.h suggestivelineedit.h \
   adif.h \
   coordinate.h \
   edi.h \
   finestraqsl.h \
   linee.h \
   locatoripreferiti.h \
   mappasrpc.h \
   miaradio.h \
   nuovolog.h \
   qso.h \
   traduttore.h \
   informazionisu.h

FORMS += mainwindow.ui \
   locatoripreferiti.ui \
   mappaconfig.ui \
   mappasrpc.ui \
   miaradio.ui \
   nuovolog.ui \
   tx.ui

SOURCES += databasemanager.cpp \
           geoconversione.cpp \
           geodb.cpp \
           adif.cpp \
           coordinate.cpp \
           coordinate_cq.cpp \
           coordinate_itu.cpp \
           edi.cpp \
           finestraqsl.cpp \
           linee.cpp \
           locatoripreferiti.cpp \
           main.cpp \
           mainwindow.cpp \
           mainwindow_createdb.cpp \
           mappa.cpp \
           mappasrpc.cpp \
           miaradio.cpp \
           nuovolog.cpp \
           qso.cpp \
           suggestivelineedit.cpp \
           traduttore.cpp \
           informazionisu.cpp

RESOURCES += \
   icone.qrc \
   i18n.qrc

# Localizzazioni (usa lupdate/lrelease per generare .ts/.qm)
TRANSLATIONS += \
   i18n/RFLog_it_IT.ts \
   i18n/RFLog_en_US.ts \
   i18n/RFLog_es_ES.ts \
   i18n/RFLog_fr_FR.ts \
   i18n/RFLog_de_DE.ts

RC_FILE = appicon.rc

DISTFILES += \
   .gitignore \
   LICENSE.txt \
   LICENSE_locatoriDB.txt \
   README.md \
   README_ITA.md \
   appicon.rc


# Flag comuni a tutte le configurazioni
QMAKE_CXXFLAGS += -Wall

# Release: ottimizzazione, LTO (va passato anche in compilazione, non solo al linker)
# e sezioni separate per permettere a --gc-sections di eliminare il codice inutilizzato.
# Questi flag sono per GCC/Clang (anche MinGW su Windows).
QMAKE_CXXFLAGS_RELEASE = -O2 -DNDEBUG -flto -ffunction-sections -fdata-sections
QMAKE_LFLAGS_RELEASE += -flto
!macx: QMAKE_LFLAGS_RELEASE += -Wl,--gc-sections
macx: QMAKE_LFLAGS_RELEASE += -Wl,-dead_strip   # il linker di Apple non conosce --gc-sections

# Debug: niente LTO, così la compilazione resta veloce e il debugger funziona bene
QMAKE_CXXFLAGS_DEBUG = -g -DDEBUG
