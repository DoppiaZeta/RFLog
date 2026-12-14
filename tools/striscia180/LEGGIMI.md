# Striscia 177°20' E - 180°

Il `locatori_fine.db` originale non aveva le caselle tra 177°20' E e il meridiano 180°:
mancavano parte della Chukotka, l'isola di Wrangel, quasi tutte le Figi, Capo Est della
Nuova Zelanda, alcune Aleutine e un pezzo di Antartide. Questi script le hanno aggiunte
(dicembre 2026, 9869 caselle) a `locatori.db`.

1. Scaricare i confini GADM 4.1 in GeoJSON (livello 2: RUS, USA, FJI, NZL; TUV livello 1; ATA livello 0)
   da https://geodata.ucdavis.edu/gadm/gadm4.1/json/ e scompattarli in una cartella.
2. `python3 striscia.py <questa cartella> locatori.db <cartella GADM> celle.json`
   calcola le caselle (terra se il centro della casella è dentro un poligono GADM, come nel resto del database).
3. `python3 applica.py <questa cartella> locatori.db`
   prende le altitudini GEBCO 2020 da OpenTopoData (salvate in `altezze.json`), crea le aree che mancano,
   inserisce le caselle, aggiorna i riquadri e sceglie per le aree nuove colori diversi dalle confinanti.

Serve `shapely` (pip). Prima di applicare, lo stesso metodo è stato confrontato con la striscia
173°20' - 177°20' E già presente: terra e mare coincidono nel 98,7% delle caselle.
