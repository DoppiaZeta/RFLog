#ifndef MAPPASRPC_H
#define MAPPASRPC_H

#include <QDialog>
#include "geodb.h"
#include "mappa.h"

#include "ui_mappasrpc.h"

class MappaSRPC : public QDialog
{
    Q_OBJECT

public:
    explicit MappaSRPC(GeoDB *geoDb, const QString & statoDefault, QWidget *parent = nullptr);
    ~MappaSRPC();

    Mappa::tipoMappa getTipo() const;
    QString getStato() const;
    bool getApplica() const;

private slots:
    void applicaOK();

private:
    GeoDB *geo;
    bool applica;

    Ui::MappaSRPC *ui;
};

#endif // MAPPASRPC_H
