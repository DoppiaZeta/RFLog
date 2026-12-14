#ifndef GEOCONVERSIONE_H
#define GEOCONVERSIONE_H

#include <QString>
#include <QTextStream>

namespace GeoConversione {
// Converte il vecchio locatori_fine.db nel formato di GeoDB. Scrive i passaggi e le
// anomalie trovate su log. Restituisce false (con il motivo in errore) se fallisce;
// in quel caso destinazione non viene creata.
bool converti(const QString &origine, const QString &destinazione, QTextStream &log, QString *errore = nullptr);
}

#endif // GEOCONVERSIONE_H
