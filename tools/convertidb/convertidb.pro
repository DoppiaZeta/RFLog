# Strumento da riga di comando: converte locatori_fine.db (vecchio formato)
# in locatori.db (formato normalizzato, versione 2).
#
#   qmake6 convertidb.pro && make
#   ./convertidb locatori_fine.db locatori.db

TEMPLATE = app
TARGET = convertidb
CONFIG += console c++17
CONFIG -= app_bundle
QT += core sql concurrent


SRC = ../..
INCLUDEPATH += $$SRC

HEADERS += $$SRC/geoconversione.h $$SRC/geodb.h $$SRC/databasemanager.h $$SRC/coordinate.h
SOURCES += main.cpp \
           $$SRC/geoconversione.cpp \
           $$SRC/geodb.cpp \
           $$SRC/databasemanager.cpp \
           $$SRC/coordinate.cpp \
           $$SRC/coordinate_cq.cpp \
           $$SRC/coordinate_itu.cpp

QMAKE_CXXFLAGS_RELEASE = -O2
