"""Carica i poligoni GADM e risponde: quale area contiene il punto (lon, lat)?"""
import json, glob
from shapely.geometry import shape, Point, box
from shapely.strtree import STRtree

def carica(cartella, finestra):
    """finestra: lista di box (lon_min, lat_min, lon_max, lat_max) dove servono i poligoni."""
    zone = [box(*f) for f in finestra]
    geoms, attr = [], []
    for f in sorted(glob.glob(cartella + '/*.json')):
        d = json.load(open(f, encoding='utf-8'))
        for ft in d['features']:
            g = shape(ft['geometry'])
            if not any(g.intersects(z) for z in zone):
                continue
            p = ft['properties']
            g = g.intersection(box(-180, -90, 180, 90))
            parti = [g.intersection(z) for z in zone]
            from shapely.ops import unary_union
            g = unary_union([x for x in parti if not x.is_empty])
            geoms.append(g)
            attr.append((p.get('COUNTRY'), p.get('NAME_1'), p.get('NAME_2')))
    return geoms, attr, STRtree(geoms)

def trova(geoms, attr, albero, lon, lat):
    pt = Point(lon, lat)
    for i in albero.query(pt, predicate='intersects'):
        return attr[i]
    return None
