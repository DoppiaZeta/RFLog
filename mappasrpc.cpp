#include "mappasrpc.h"

MappaSRPC::MappaSRPC(GeoDB *geoDb, const QString &statoDefault, QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::MappaSRPC)
{
    geo = geoDb;
    applica = false;
    ui->setupUi(this);

    ui->stati->addItems(geo->stati());

    ui->stati->setCurrentText(statoDefault);

    connect(ui->applicaOK, &QPushButton::clicked, this, &MappaSRPC::applicaOK);
}

MappaSRPC::~MappaSRPC()
{
    delete ui;
}

void MappaSRPC::applicaOK() {
    applica = true;
    close();
}

bool MappaSRPC::getApplica() const {
    return applica;
}

Mappa::tipoMappa MappaSRPC::getTipo() const {
    if(ui->radioR->isChecked())
        return Mappa::tipoMappa::regioni;
    if(ui->radioP->isChecked())
        return Mappa::tipoMappa::provincie;
    if(ui->radioC->isChecked())
        return Mappa::tipoMappa::comuni;

    return Mappa::tipoMappa::stati;
}

QString MappaSRPC::getStato() const {
    return ui->stati->currentText();
}
