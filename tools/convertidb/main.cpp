// convertidb: converte il vecchio locatori_fine.db nel formato normalizzato (locatori.db).
// L'app fa la stessa conversione da sola al primo avvio; questo strumento serve per
// farla a mano o per rigenerare il file da distribuire.
//
//   convertidb <vecchio locatori_fine.db> <nuovo locatori.db>

#include <QCoreApplication>
#include <QTextStream>

#include "geoconversione.h"

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTextStream out(stdout);
    if (argc != 3) {
        out << "uso: convertidb <vecchio locatori_fine.db> <nuovo locatori.db>" << Qt::endl;
        return 2;
    }
    const bool ok = GeoConversione::converti(QString::fromLocal8Bit(argv[1]), QString::fromLocal8Bit(argv[2]), out);
    return ok ? 0 : 1;
}
