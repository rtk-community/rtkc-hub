# SPDX-License-Identifier: AGPL-3.0-or-later
"""Positions RTCM et bases fabriquées pour les essais locaux de liaison."""
from math import cos, radians, sin, sqrt


def ecef(lat, lon):
    """Point à 150 m de hauteur, en mètres (WGS84)."""
    a, b = radians(lat), radians(lon)
    e2 = 0.00669437999014
    r = 6378137 / sqrt(1 - e2 * sin(a)**2)
    return (r + 150)*cos(a)*cos(b), (r + 150)*cos(a)*sin(b), (r*(1-e2) + 150)*sin(a)


def position(sql, mp, lat=48.58, lon=7.75, age=0):
    x, y, z = ecef(lat, lon)
    sql(f"""INSERT INTO stream_qc(mountpoint,window_s,bytes,frames,crc_errors,epochs,
            msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,pos_x,pos_y,pos_z,score,last_by_type)
            VALUES ('{mp}',10,25,1,0,1,'{{"1005":1}}','{{}}','{{}}',true,false,false,false,{x},{y},{z},99,
            jsonb_build_object('1005',floor((extract(epoch from now())-{age})*1000)::bigint))""")
    sql(f"""UPDATE base_attente SET recu_1005=now()-make_interval(secs=>{age}),
            x_1005={x},y_1005={y},z_1005={z} WHERE mountpoint='{mp}'""")
    return x, y, z
