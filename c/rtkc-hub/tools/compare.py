#!/usr/bin/env python3
"""Preuve d'équivalence de mh_auth : la version Rust du hub est l'oracle.

Fabrique des milliers d'entrées (jetons JWT signés ou abîmés, chaînes PHC argon2, adresses,
jetons de station, jetons de réinitialisation), les envoie EN MÊME TEMPS à l'oracle Rust
(oracle/, qui appelle le vrai code de crates/hub) et au programme C (tools/mh_auth_cli.c), puis
compare les réponses ligne à ligne.

Verdicts :
  identique         les deux répondent exactement pareil (attendu partout) ;
  C plus strict     le Rust accepte, le C refuse : permis SEULEMENT pour les familles d'entrées
                    marquées « strict-connu » (formes que le hub n'émet jamais, documentées dans
                    docs/hub-c/architecture.md) ;
  ÉCART             tout le reste (le C accepte ce que le Rust refuse, ou répond autre chose) :
                    échec de la preuve.

Usage : compare.py --oracle BIN --c BIN [--n 4000] [--seed 1] [--corpus DIR] [--corpus-phc DIR]
"""
import argparse
import base64
import collections
import ctypes
import ctypes.util
import hashlib
import hmac
import json
import os
import random
import re
import subprocess
import sys
import time

SECRET = b"0123456789abcdef0123456789abcdef0123"  # secret d'essai, pas un vrai secret
FUZZ_SECRET = b"secret-de-fuzzing-0123456789abcdef"  # le même que fuzz/fuzz_jwt.c


def hx(b):
    if isinstance(b, str):
        b = b.encode("utf-8", "surrogatepass")
    return b.hex()


def b64u(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def b64s(b):
    return base64.b64encode(b).rstrip(b"=").decode()


def sign(secret, header, payload):
    msg = b64u(header) + "." + b64u(payload)
    sig = b64u(hmac.new(secret, msg.encode(), hashlib.sha256).digest())
    return msg + "." + sig


# --------------------------------------------------------------------------- argon2 (générateur)

class Argon2:
    """Fabrique des chaînes PHC valides à petits paramètres (rapides). Le juge reste le Rust."""

    class Ctx(ctypes.Structure):
        _fields_ = [
            ("out", ctypes.c_void_p), ("outlen", ctypes.c_uint32),
            ("pwd", ctypes.c_void_p), ("pwdlen", ctypes.c_uint32),
            ("salt", ctypes.c_void_p), ("saltlen", ctypes.c_uint32),
            ("secret", ctypes.c_void_p), ("secretlen", ctypes.c_uint32),
            ("ad", ctypes.c_void_p), ("adlen", ctypes.c_uint32),
            ("t_cost", ctypes.c_uint32), ("m_cost", ctypes.c_uint32),
            ("lanes", ctypes.c_uint32), ("threads", ctypes.c_uint32),
            ("version", ctypes.c_uint32),
            ("allocate_cbk", ctypes.c_void_p), ("free_cbk", ctypes.c_void_p),
            ("flags", ctypes.c_uint32),
        ]

    def __init__(self):
        name = ctypes.util.find_library("argon2") or "libargon2.so.1"
        self.lib = ctypes.CDLL(name)
        self.lib.argon2_ctx.argtypes = [ctypes.POINTER(self.Ctx), ctypes.c_int]

    def raw(self, typ, version, m, t, p, pwd, salt, outlen, ad=b""):
        out = ctypes.create_string_buffer(outlen)
        pb = ctypes.create_string_buffer(pwd or b"\0", max(len(pwd), 1))
        sb = ctypes.create_string_buffer(salt, len(salt))
        ab = ctypes.create_string_buffer(ad or b"\0", max(len(ad), 1))
        c = self.Ctx(ctypes.cast(out, ctypes.c_void_p), outlen,
                     ctypes.cast(pb, ctypes.c_void_p), len(pwd),
                     ctypes.cast(sb, ctypes.c_void_p), len(salt),
                     None, 0,
                     ctypes.cast(ab, ctypes.c_void_p) if ad else None, len(ad),
                     t, m, p, 1, version, None, None, 0)
        rc = self.lib.argon2_ctx(ctypes.byref(c), {"argon2d": 0, "argon2i": 1, "argon2id": 2}[typ])
        if rc != 0:
            raise RuntimeError(f"argon2_ctx {rc}")
        return out.raw


# --------------------------------------------------------------------------- générateurs

UNI_WS = ["\t", "\n", "\x0b", "\x0c", "\r", " ", "\x85", "\xa0", " ", " ", " ",
          " ", " ", " ", " ", " ", "　"]
NOT_WS = ["​", "﻿", "᠎", "\x1c", "\x1f", "x", "é"]
ROLES = ["viewer", "owner", "operator", "admin"]


def rand_name(r):
    pool = ["alice", "Bob", "é", "日本", "😀", '"', "\\", "/", "\n", "\t", "\x00", "\x01", "\x1f",
            "\x7f", " ", " ", "<", "&"]
    return "".join(r.choice(pool) for _ in range(r.randint(0, 6)))


def deep(n, leaf="1", kind="a"):
    s = leaf
    for _ in range(n):
        s = "[" + s + "]" if kind == "a" else '{"k":' + s + "}"
    return s


def jwt_cases(r, n, now):
    """(famille, ligne, attente) ; attente = 'eq' ou 'strict-ok' (C plus strict permis)."""
    out = []
    S = hx(SECRET)
    std_h = b'{"typ":"JWT","alg":"HS256"}'

    def tok(fam, header, payload, exp="eq", secret=SECRET):
        out.append((fam, f"check {S} {hx(sign(secret, header, payload))}", exp))

    def P(**kw):
        d = {"sub": 7, "name": "alice", "role": "operator", "exp": now + 3600}
        d.update(kw)
        return json.dumps({k: v for k, v in d.items() if v is not ...}).encode()

    # En-têtes
    headers = [
        (b'{"alg":"HS256"}', "eq"), (std_h, "eq"), (b' {"alg" : "HS256"} \n', "eq"),
        (b'{"alg":"HS384"}', "eq"), (b'{"alg":"none"}', "eq"), (b'{"alg":"hs256"}', "eq"),
        (b'{"typ":"JWT"}', "eq"), (b'{"alg":null}', "eq"), (b'{"alg":["HS256"]}', "eq"),
        (b'{"alg":{"HS256":null}}', "eq"), (b'{"alg":{"HS256":1}}', "eq"),
        (b'{"alg":{"HS256":null,"HS384":null}}', "eq"), (b'{"alg":"HS256","typ":null}', "eq"),
        (b'{"alg":"HS256","typ":5}', "eq"), (b'{"alg":"HS256","kid":"k1"}', "eq"),
        (b'{"alg":"HS256","kid":3}', "eq"), (b'{"alg":"HS256","x5c":[]}', "eq"),
        (b'{"alg":"HS256","x5c":["a"]}', "eq"), (b'{"alg":"HS256","x5c":[1]}', "eq"),
        (b'{"alg":"HS256","x5c":"a"}', "eq"), (b'{"alg":"HS256","jwk":null}', "eq"),
        (b'{"alg":"HS256","jwk":{}}', "strict-ok"), (b'{"alg":"HS256","jwk":{"kty":"oct","k":"AAAA"}}', "strict-ok"),
        (b'{"alg":"HS256","alg":"HS256"}', "eq"), (b'{"alg":"HS256","zz":1,"zz":2}', "strict-ok"),
        (b'[null,"HS256",null,null,null,null,null,null,null,null]', "strict-ok"),
        (b'{"alg":"HS256"}x', "eq"), (b'{"alg":"HS256","z":"\xff"}', "strict-ok"),
        (b'{"\\u0061lg":"HS256"}', "eq"), (b'{"alg":"HS256","x5t#S256":"a"}', "eq"),
        (b'{"alg":"HS256","x5t#S256":1}', "eq"), (b'', "eq"), (b'null', "eq"), (b'"HS256"', "eq"),
        (b'{"alg":"HS256","z":' + deep(300).encode() + b'}', "eq"),
        (b'{"alg":"HS256","z":' + deep(126).encode() + b'}', "eq"),
        (b'{"alg":"HS256","z":' + deep(127).encode() + b'}', "eq"),
        (b'{"alg":"HS256","crit":null}', "eq"), (b'{"alg":"HS256","crit":[]}', "eq"),
        (b'{"alg":"HS256","crit":["zz"],"zz":1}', "eq"), (b'{"alg":"HS256","crit":"b64"}', "eq"),
        (b'{"alg":"HS256","crit":["b64"]}', "eq"), (b'{"alg":"HS256","crit":[1],"b64":true}', "eq"),
        (b'{"alg":"HS256","crit":["b64"],"b64":true}', "eq"),
        (b'{"alg":"HS256","crit":["b64","b64"],"b64":true}', "eq"),
        (b'{"alg":"HS256","b64":true}', "eq"), (b'{"alg":"HS256","b64":false}', "eq"),
        (b'{"alg":"HS256","b64":null}', "eq"), (b'{"alg":"HS256","b64":1}', "eq"),
        (b'{"alg":"HS256","enc":"x"}', "eq"), (b'{"alg":"HS256","enc":1}', "eq"),
        (b'{"alg":"HS256","zip":"DEF"}', "eq"), (b'{"alg":"HS256","zip":1}', "eq"),
        (b'{"alg":"HS256","url":1}', "eq"), (b'{"alg":"HS256","nonce":[1]}', "eq"),
        (b'{"alg":"HS256","z":' + deep(2100).encode() + b'}', "strict-ok"),
    ]
    for h, e in headers:
        tok("en-tête", h, P(), e)

    # Revendications : chaque champ, valeurs valides et invalides
    vals = {
        "sub": [7, -1, 0, 9223372036854775807, -9223372036854775808, 9223372036854775808, 1.0,
                "7", None, ..., [7]],
        "name": ["", "alice", "é😀", '"\\/', "a\x00b", " ", 5, None, ...],
        "role": ROLES + ["Admin", "root", "", {"admin": None}, {"admin": 1},
                         {"admin": None, "viewer": None}, {"root": None}, None, 3, ...],
        "exp": [now + 3600, now + 10 ** 6, now - 30, now - 120, 0, float(now + 3600), str(now + 3600),
                -5, None, ..., 2 ** 64, [now + 3600]],
        "gen": [..., None, 0, 5, -3, 1.5, "5", [1], 9223372036854775807],
        "aud": [..., None, "x", [], ["x"], ["x", "x"], ["x", 1], 1, {}, {"a": "b"}, True],
        "iss": [..., None, "x", ["x"], 1, {"a": 1}],
        "nbf": [..., None, 1, -1, 1.5, "x", [], {}, [1], {"a": 1}, now + 10 ** 6, True],
        "zz": [..., None, 1, "x", [1, {"a": []}], {"a": {"b": None}}],
    }
    for k, vs in vals.items():
        for v in vs:
            exp = "eq"
            if k == "exp" and v == 2 ** 64:
                exp = "eq"
            tok("revendication-" + k, std_h, P(**{k: v}), exp)
    # exp au-delà de 2^63 : u64 pour le Rust, entier signé pour jansson
    tok("strict-exp-2^63", std_h, P(exp=2 ** 63), "strict-ok")
    tok("strict-exp-2^63", std_h, P(exp=2 ** 64 - 1), "strict-ok")
    # Profondeur de « aud » / « iss » (serde_json : 128 niveaux, tampon des énumérations)
    for d in (1, 2, 64, 124, 125, 126, 127, 128, 129, 200):
        for key in ("aud", "iss", "zz", "nbf"):
            for kind in ("a", "o"):
                body = ('{"sub":7,"name":"a","role":"admin","exp":%d,"%s":%s}'
                        % (now + 3600, key, deep(d, "1", kind))).encode()
                tok("profondeur-" + key, std_h, body)
    tok("strict-profondeur-inconnu", std_h,
        ('{"sub":7,"name":"a","role":"admin","exp":%d,"zz":%s}' % (now + 3600, deep(2100))).encode(),
        "strict-ok")
    # Formes JSON délicates
    base = '"sub":7,"name":"a","role":"admin","exp":%d' % (now + 3600)
    raw = [
        ('{%s,"sub":8}' % base, "eq"), ('{%s,"zz":1,"zz":2}' % base, "strict-ok"),
        ('{%s,"name":"b"}' % base, "eq"), ('{%s,"aud":"a","aud":"b"}' % base, "eq"),
        ('{%s,"nbf":1,"nbf":2}' % base, "eq"), ('{%s,"zz":1e400}' % base, "strict-ok"),
        ('{%s,"zz":123456789012345678901234567890}' % base, "strict-ok"),
        ('{%s,"zz":-0}' % base, "strict-ok"), ('{%s,"nbf":-0}' % base, "strict-ok"),
        ('{%s,"zz":[-0.0,-0e1,"-0"]}' % base, "eq"),
        ('{"sub":7,"name":"a","role":"admin","exp":%d,"gen":-0}' % (now + 3600), "eq"), ('{%s,"zz":1.5e3}' % base, "eq"),
        ('{"sub":-0,"name":"a","role":"admin","exp":%d}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"a","role":"admin","exp":%d.0}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"a","role":"admin","exp":%de0}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"\\ud800","role":"admin","exp":%d}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"\\ud83d\\ude00","role":"admin","exp":%d}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"\\u0000","role":"admin","exp":%d}' % (now + 3600), "eq"),
        ('{%s,"zz":"\\ud800"}' % base, "strict-ok"), ('{%s,"zz":"\\x"}' % base, "eq"),
        ('{"\\u0073ub":7,"name":"a","role":"admin","exp":%d}' % (now + 3600), "eq"),
        ('{"sub":7,"name":"a","role":"\\u0061dmin","exp":%d}' % (now + 3600), "eq"),
        (' {%s} ' % base, "eq"), ('{%s}x' % base, "eq"), ('{%s},' % base, "eq"),
        ('{%s,}' % base, "eq"), ('[7,"a","admin",%d,null]' % (now + 3600), "strict-ok"),
        ('[%d,"a","admin",1,null]' % (now + 3600), "strict-ok"),
        ('[7,"a","admin",%d]' % (now + 3600), "eq"), ('"x"', "eq"), ("null", "eq"), ("", "eq"),
        ('{%s,"aud":null,"iss":null,"nbf":null}' % base, "eq"),
        ('{%s,"aud":["a",1,"b"]}' % base, "eq"), ('{%s,"nbf":[ ]}' % base, "eq"),
        ('{%s,"nbf":{ }}' % base, "eq"),
    ]
    for body, e in raw:
        tok("json-délicat", std_h, body.encode(), e)
    tok("strict-utf8-ignoré", std_h, b'{' + base.encode() + b',"zz":"\xff\xfe"}', "strict-ok")
    tok("json-délicat", std_h, b'{"sub":7,"name":"\xff","role":"admin","exp":%d}' % (now + 3600))
    tok("json-délicat", std_h, b'\xef\xbb\xbf{' + base.encode() + b'}')

    # Jetons abîmés autour d'un jeton valide
    good = sign(SECRET, std_h, P())
    h, p, s = good.split(".")
    damaged = [good, good + "=", h + "=." + p + "." + s, h + "." + p + "=." + s, h + "." + p,
               good + ".x", "." + good, h + "." + p + "." + s[:-1], h + "." + p + "." + s + "A",
               "", ".", "..", "a.b.c", " " + good, good + " ", h + ".." + s,
               h + "." + p + "." + s[:-1] + chr(ord(s[-1]) ^ 1)]
    # signature non canonique : même octets, derniers bits non nuls
    last = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
    i = last.index(s[-1])
    damaged.append(h + "." + p + "." + s[:-1] + last[(i & ~3) | ((i + 1) & 3)])
    for t in damaged:
        out.append(("jeton-abîmé", f"check {S} {hx(t)}", "eq"))
    out.append(("mauvais-secret", f"check {hx(b'autre')} {hx(good)}", "eq"))
    out.append(("secret-vide", f"check  {hx(sign(b'', std_h, P()))}", "eq"))

    # Mutations aléatoires d'un JSON valide, re-signé
    for _ in range(n):
        body = bytearray(P(name=rand_name(r), role=r.choice(ROLES), gen=r.choice([..., None, r.randint(-5, 5)])))
        for _ in range(r.randint(1, 3)):
            op = r.random()
            j = r.randrange(len(body) + 1)
            if op < 0.4 and body:
                del body[min(j, len(body) - 1)]
            elif op < 0.8:
                body.insert(j, r.choice(b'{}[],:"\\01-e.tnf a\xc3\xa9'))
            elif body:
                body[min(j, len(body) - 1)] = r.randrange(256)
        out.append(("mutation-json", f"check {S} {hx(sign(SECRET, std_h, bytes(body)))}", "strict-ok"))
    return out


def phc_cases(r, n, a2):
    out = []

    def V(fam, pw, phc, exp="eq"):
        out.append((fam, f"verify {hx(pw)} {hx(phc)}", exp))

    pw = b"s3cret!"
    salt = b"saltsalt12345678"
    def mk(typ="argon2id", v=0x13, m=16, t=1, p=1, salt=salt, outlen=32, ad=b"", pwd=pw):
        try:
            return a2.raw(typ, v, m, t, p, pwd, salt, outlen, ad)
        except RuntimeError:  # paramètres refusés par libargon2 (sel < 8 octets…) : sortie bidon
            return b"\x42" * outlen

    h = mk()
    S, H = b64s(salt), b64s(h)
    good = f"$argon2id$v=19$m=16,t=1,p=1${S}${H}"
    V("phc-valide", pw, good)
    V("phc-valide", b"autre", good)
    V("phc-valide", b"", f"$argon2id$v=19$m=16,t=1,p=1${S}${b64s(mk(pwd=b''))}")
    for typ in ("argon2d", "argon2i"):
        V("phc-algorithme", pw, f"${typ}$v=19$m=16,t=1,p=1${S}${b64s(mk(typ=typ))}")
    V("phc-version", pw, f"$argon2id$v=16$m=16,t=1,p=1${S}${b64s(mk(v=0x10))}")
    V("phc-version", pw, f"$argon2id$v=19$m=16,t=1,p=1${S}${b64s(mk(v=0x10))}")
    V("phc-version", pw, f"$argon2id$m=16,t=1,p=1${S}${H}")
    for v in ("v=18", "v=", "v=019", "v=0x13", "v=19,m=16", "v=4294967296", "v=+19"):
        V("phc-version", pw, f"$argon2id${v}$m=16,t=1,p=1${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$t=1,m=16,p=1${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=8,m=16,t=1,p=1${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,m=8,t=1,p=1${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=32,t=2,p=2${S}${b64s(mk(m=32, t=2, p=2))}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=17,t=1,p=1${S}${b64s(mk(m=17))}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,keyid=AAAA${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,keyid=AAAAAAAAAAA${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,keyid=AAAAAAAAAAAA${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,keyid=A${S}${H}")
    ad = b"donnees-associees"
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,data={b64s(ad)}${S}${b64s(mk(ad=ad))}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,data={b64s(ad)}${S}${H}")
    V("phc-paramètres", pw, f"$argon2id$v=19$m=16,t=1,p=1,data={b64s(b'x' * 33)}${S}${H}")
    for prm in ("m=016,t=1,p=1", "m=,t=1,p=1", "x=1,m=16", "m=16,t=1,p=1,", ",m=16", "m=16,,t=1",
                "m=7,t=1,p=1", "m=16,t=0,p=1", "m=16,t=1,p=0", "m=16,t=1,p=3",
                "m=16,t=1,p=16777216", "m=16=1,t=1", "M=16", "m=16,t=1,p=1,x" + "y" * 120,
                "m=4294967296", "m=16,t=1,p=1,keyid=" + "A" * 65, "m=1a"):
        V("phc-paramètres", pw, f"$argon2id$v=19${prm}${S}${H}")
    for sl in (b"abcdefg", b"abcdefgh", b"x" * 48, b"y" * 47):
        V("phc-sel", pw, f"$argon2id$v=19$m=16,t=1,p=1${b64s(sl)}${b64s(mk(salt=sl))}")
    for st in ("abc", "abcd", "abcde", "a" * 65, "abcdefgh.ij", "abcdefgh-ij", S[:-1] + "B",
               "abcdefghijk="):
        V("phc-sel", pw, f"$argon2id$v=19$m=16,t=1,p=1${st}${H}")
    for ol in (4, 9, 10, 11, 63, 64):
        V("phc-sortie", pw, f"$argon2id$v=19$m=16,t=1,p=1${S}${b64s(mk(outlen=ol))}")
    hh = b64s(mk(outlen=65))
    V("phc-sortie", pw, f"$argon2id$v=19$m=16,t=1,p=1${S}${hh}")
    V("phc-sortie", pw, f"$argon2id$v=19$m=16,t=1,p=1${S}${H[:-1] + 'B'}")
    V("phc-sortie", pw, f"$argon2id$v=19$m=16,t=1,p=1${S}${H}=")
    for s in ("", "$", "$argon2id", "argon2id$v=19", "$argon2id$v=19$m=16,t=1,p=1$" + S,
              good + "$", good + "$x", "$Argon2id" + good[9:], "$argon2$v=19$m=16,t=1,p=1$" + S + "$" + H,
              "$scrypt" + good[9:], "$" + "a" * 33 + good[9:], "$$" + good[1:], " " + good, good + " ",
              f"$argon2id${S}${H}", f"$argon2id$v=19${S}${H}"):
        V("phc-forme", pw, s)
    # mutations aléatoires
    alphabet = "$=,.-+/0123456789abcdefmtpvAZ"
    for _ in range(n):
        s = list(good)
        for _ in range(r.randint(1, 3)):
            j = r.randrange(len(s) + 1)
            op = r.random()
            if op < 0.35 and s:
                del s[min(j, len(s) - 1)]
            elif op < 0.7:
                s.insert(j, r.choice(alphabet))
            elif s:
                s[min(j, len(s) - 1)] = r.choice(alphabet)
        s = "".join(s)
        if risky_phc(s):
            continue
        V("phc-mutation", pw, s)
    return out


def risky_phc(s):
    """Paramètres trop coûteux pour être calculés (le Rust allouerait des Gio) : on saute."""
    for name, val in re.findall(r"(?:^|[$,])([mtp])=(\d+)", s):
        v = int(val)
        if (name == "m" and v > 4096) or (name == "t" and v > 8) or (name == "p" and v > 8):
            return True
    # paramètres absents : défauts 19456 Kio, t=2 (lent mais borné) ; acceptés
    return False


def misc_cases(r, n):
    out = []
    for s in ROLES + ["Admin", "", "root", "admin ", "viewer\x00", "opérateur"]:
        out.append(("rôle", f"role {hx(s)}", "eq"))
    fixed4 = [[10, 0, 0, 1], [172, 15, 0, 1], [172, 16, 0, 1], [172, 31, 255, 255], [172, 32, 0, 1],
              [192, 168, 1, 8], [192, 169, 0, 1], [127, 0, 0, 1], [127, 255, 255, 255],
              [169, 254, 1, 1], [169, 255, 0, 1], [8, 8, 8, 8], [0, 0, 0, 0], [255, 255, 255, 255],
              [100, 64, 0, 1]]
    for a in fixed4:
        out.append(("adresse", f"priv {bytes(a).hex()}", "eq"))
    def v6(*segs):
        return b"".join(x.to_bytes(2, "big") for x in segs)
    fixed6 = [v6(0, 0, 0, 0, 0, 0, 0, 1), v6(0, 0, 0, 0, 0, 0, 0, 0), v6(0xfc00, 0, 0, 0, 0, 0, 0, 1),
              v6(0xfd00, 0, 0, 0, 0, 0, 0, 1), v6(0xfe80, 0, 0, 0, 0, 0, 0, 1), v6(0xfebf, 0, 0, 0, 0, 0, 0, 1),
              v6(0xfec0, 0, 0, 0, 0, 0, 0, 1), v6(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1),
              v6(0, 0, 0, 0, 0, 0xffff, 0xc0a8, 0x0002), v6(0, 0, 0, 0, 0, 0xffff, 0x0102, 0x0304),
              v6(0, 0, 0, 0, 0, 0, 0x0a00, 0x0001), v6(0x64, 0xff9b, 0, 0, 0, 0, 0x0a00, 1),
              v6(0, 0, 0, 0, 0, 0xffff, 0x7f00, 1), v6(0xff02, 0, 0, 0, 0, 0, 0, 1)]
    for a in fixed6:
        out.append(("adresse", f"priv {a.hex()}", "eq"))
    for _ in range(n):
        k = r.choice([4, 16])
        b = bytearray(r.randbytes(k))
        if k == 16 and r.random() < 0.3:
            b[:12] = b"\0" * 10 + b"\xff\xff"
        if r.random() < 0.3:
            b[0] = r.choice([10, 127, 169, 172, 192, 0xfc, 0xfd, 0xfe, 0])
        out.append(("adresse", f"priv {bytes(b).hex()}", "eq"))
    tc = "abcXYZ019_-"
    for _ in range(n):
        i = "".join(r.choice(tc) for _ in range(r.choice([11, 12, 12, 12, 13])))
        s = "".join(r.choice(tc) for _ in range(r.choice([31, 32, 32, 32, 33])))
        t = r.choice(["st1.", "st1.", "st1.", "st2.", "ST1.", "st1", "ai1."]) + i + r.choice([".", ".", ":", ".."]) + s
        if r.random() < 0.2:
            j = r.randrange(len(t))
            t = t[:j] + r.choice(["/", "=", "é", " ", ".", "\x00"]) + t[j + 1:]
        out.append(("jeton-station", f"st1 {hx(t)}", "eq"))
    for _ in range(n):
        core = "".join(r.choice("abcXYZ09-_é ") for _ in range(r.randint(0, 20)))
        t = "".join(r.choice(UNI_WS + NOT_WS) for _ in range(r.randint(0, 3))) + core + \
            "".join(r.choice(UNI_WS + NOT_WS) for _ in range(r.randint(0, 3)))
        out.append(("empreinte-jeton", f"thash {hx(t)}", "eq"))
    return out


# --------------------------------------------------------------------------- exécution

def run(binary, lines, env=None):
    data = ("\n".join(lines) + "\n").encode()
    p = subprocess.run([binary], input=data, capture_output=True, env=env, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    res = p.stdout.decode().split("\n")
    if len(res) - 1 != len(lines):
        sys.exit(f"{binary} : {len(res) - 1} réponses pour {len(lines)} lignes")
    return res[:-1]


def verdict(line, ro, co):
    if ro == co:
        return "identique"
    accept_r = ro.startswith("ok") or ro == "1"
    accept_c = co.startswith("ok") or co == "1"
    if accept_r and co in ("none", "0"):
        return "C plus strict"
    return "ÉCART"


def corpus_cases(directory, kind):
    out = []
    if not directory or not os.path.isdir(directory):
        return out
    for name in sorted(os.listdir(directory)):
        with open(os.path.join(directory, name), "rb") as f:
            data = f.read()
        if kind == "jwt":
            # Même construction que fuzz/fuzz_jwt.c : octet 0 pair = jeton brut, impair =
            # en-tête \0 charge utile, signés avec FUZZ_SECRET.
            if not data:
                continue
            if data[0] % 2 == 0:
                tokb = data[1:]
            else:
                hdr, _, pl = data[1:].partition(b"\0")
                tokb = sign(FUZZ_SECRET, hdr, pl).encode()
            try:
                tokb.decode("utf-8")
            except UnicodeDecodeError:
                continue
            out.append(("corpus-fuzz-jwt", f"check {hx(FUZZ_SECRET)} {tokb.hex()}", "strict-ok"))
        else:
            try:
                s = data.decode("utf-8")
            except UnicodeDecodeError:
                continue
            if risky_phc(s):
                continue
            out.append(("corpus-fuzz-phc", f"verify {hx('pw')} {hx(s)}", "strict-ok"))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--n", type=int, default=3000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--corpus")
    ap.add_argument("--corpus-phc")
    ap.add_argument("--show", type=int, default=15)
    a = ap.parse_args()
    r = random.Random(a.seed)
    a2 = Argon2()
    now = int(time.time())
    t0 = time.time()

    cases = []
    cases += jwt_cases(r, a.n, now)
    cases += phc_cases(r, a.n // 3, a2)
    cases += misc_cases(r, a.n // 3)
    cases += corpus_cases(a.corpus, "jwt")
    cases += corpus_cases(a.corpus_phc, "phc")

    # Émission : jetons émis par le Rust, puis par le C, vérifiés par les deux ;
    # chaînes PHC produites par chacun, vérifiées par les deux (argon2 réel, 19 Mio).
    issue_lines = []
    for i in range(200):
        name = rand_name(r)
        gen = r.choice(["-", str(r.randint(-3, 10 ** 12))])
        ttl = r.choice([1, 12, 24 * 365, -1])
        sec = r.choice([SECRET, b"k", "é".encode() * 20])
        issue_lines.append(f"issue {hx(sec)} {r.randint(-2**63, 2**63 - 1)} {hx(name)} {r.choice(ROLES)} {ttl} {gen}")
    ro = run(a.oracle, issue_lines)
    # Le C relit l'heure ; on lui donne celle du Rust (exp - ttl) pour comparer octet par octet.
    by_now = collections.defaultdict(list)
    for i, (line, tok) in enumerate(zip(issue_lines, ro)):
        pl = json.loads(base64.urlsafe_b64decode(tok.split(".")[1] + "=="))
        ttl = int(line.split(" ")[5])
        by_now[pl["exp"] - ttl * 3600].append(i)
    co = [None] * len(issue_lines)
    for t, idx in by_now.items():
        env = dict(os.environ, MH_NOW=str(t))
        res = run(a.c, [issue_lines[i] for i in idx], env)
        for i, v in zip(idx, res):
            co[i] = v
    for line, x, y in zip(issue_lines, ro, co):
        cases.append(("émission-identique", f"__pair {x} {y}", "eq"))
        sec = line.split(" ")[1]
        cases.append(("émission-rust→c", f"check {sec} {hx(x)}", "eq"))
        cases.append(("émission-c→rust", f"check {sec} {hx(y)}", "eq"))
    # Clé vide : aucun des deux n'émet de jeton.
    vides = [f"issue {hx(b'')} {i} {hx('admin')} {role} 12 1" for i, role in enumerate(ROLES)]
    for x, y in zip(run(a.oracle, vides), run(a.c, vides)):
        for v in (x, y):  # Le Rust ajoute le nom de l'erreur.
            cases.append(("émission-clé-vide", f"__pair {v.split(' ')[0]} err", "eq"))
    pws = ["s3cret!", "", "é😀 mot de passe", "x" * 200]
    hash_lines = [f"hash {hx(p)}" for p in pws]
    hr, hc = run(a.oracle, hash_lines), run(a.c, hash_lines)
    for p, x, y in zip(pws, hr, hc):
        for h in (x, y):
            cases.append(("argon2-réel", f"verify {hx(p)} {hx(h)}", "eq"))
            cases.append(("argon2-réel", f"verify {hx(p + '!')} {hx(h)}", "eq"))
        cases.append(("argon2-forme", f"__pair {x[:31]} {y[:31]}", "eq"))

    lines = [c[1] for c in cases if not c[1].startswith("__pair")]
    ro = iter(run(a.oracle, lines))
    cov = iter(run(a.c, lines))
    stats = collections.defaultdict(collections.Counter)
    shown = 0
    failures = 0
    for fam, line, exp in cases:
        if line.startswith("__pair"):
            _, x, y = line.split(" ")
            v = "identique" if x == y else "ÉCART"
        else:
            x, y = next(ro), next(cov)
            v = verdict(line, x, y)
        if v == "C plus strict" and exp != "strict-ok":
            v = "ÉCART"
        stats[fam][v] += 1
        if v == "ÉCART":
            failures += 1
        if v != "identique" and shown < a.show:
            shown += 1
            print(f"[{v}] {fam}: {line[:160]}\n    rust={x[:100]}\n    c   ={y[:100]}")
    # Jetons aléatoires : on ne compare pas les valeurs, seulement la forme.
    rl = [f"rand {k}" for k in (0, 1, 24, 32, 100)]
    alpha = set("ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789")
    for x, y, k in zip(run(a.oracle, rl), run(a.c, rl), (0, 1, 24, 32, 100)):
        ok = len(x) == len(y) == k and set(x) <= alpha and set(y) <= alpha
        stats["jeton-aléatoire (forme)"]["identique" if ok else "ÉCART"] += 1
        failures += 0 if ok else 1

    total = collections.Counter()
    print(f"\n{'famille':32} {'cas':>6} {'identique':>10} {'C plus strict':>14} {'ÉCART':>6}")
    for fam in sorted(stats):
        c = stats[fam]
        total.update(c)
        print(f"{fam:32} {sum(c.values()):6} {c['identique']:10} {c['C plus strict']:14} {c['ÉCART']:6}")
    print(f"{'TOTAL':32} {sum(total.values()):6} {total['identique']:10} {total['C plus strict']:14} {total['ÉCART']:6}")
    print(f"durée : {time.time() - t0:.1f} s ; graine {a.seed}")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
