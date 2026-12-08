#!/usr/bin/env python3
"""Relevé toutes les 5 s pendant scripts/charge-caster.sh : caster et simulateur (RSS, CPU en % d'un
cœur, descripteurs, fils), processeur de la machine et part des autres processus, connexions
établies sur le port du caster. Usage : charge-caster-releve.py sortie.csv PID_CASTER PORT"""
import os, sys, time

HZ = os.sysconf("SC_CLK_TCK")
out = open(sys.argv[1], "w")
caster_pid = int(sys.argv[2])
port = sys.argv[3]

def find_sim():
    for p in os.listdir("/proc"):
        if p.isdigit():
            try:
                c = open(f"/proc/{p}/cmdline", "rb").read().split(b"\0")
                if len(c) > 1 and c[0].endswith(b"gnss-sim") and c[1] == b"flotte":
                    return int(p)
            except OSError:
                pass
    return None

def proc(pid):
    try:
        st = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        ticks = int(st[11]) + int(st[12])
        rss = 0
        for l in open(f"/proc/{pid}/status"):
            if l.startswith("VmRSS"):
                rss = int(l.split()[1]) // 1024
        fds = len(os.listdir(f"/proc/{pid}/fd"))
        thr = len(os.listdir(f"/proc/{pid}/task"))
        return ticks, rss, fds, thr
    except OSError:
        return None

def ours_ticks():
    t = 0
    for p in os.listdir("/proc"):
        if p.isdigit():
            try:
                st = open(f"/proc/{p}/stat").read()
                name = st.split("(", 1)[1].rsplit(")", 1)[0]
                if name in ("caster", "gnss-sim"):
                    f = st.rsplit(")", 1)[1].split()
                    t += int(f[11]) + int(f[12])
            except (OSError, IndexError):
                pass
    return t

def machine():
    v = list(map(int, open("/proc/stat").readline().split()[1:]))
    idle = v[3] + v[4]
    return sum(v), idle

def memavail():
    d = {}
    for l in open("/proc/meminfo"):
        k, v = l.split(":")
        d[k] = int(v.split()[0])
    return 100.0 * d["MemAvailable"] / d["MemTotal"]

out.write("t,caster_cpu,caster_rss_mo,caster_fd,caster_thr,sim_cpu,sim_rss_mo,sim_fd,machine_cpu,autres_cpu,mem_dispo_pct,estab\n")
prev = {}
pm = machine()
po = ours_ticks()
t0 = time.time()
sim = None
while True:
    time.sleep(5)
    if sim is None or not os.path.exists(f"/proc/{sim}"):
        sim = find_sim()
    row = [f"{time.time() - t0:.0f}"]
    for name, pid in (("c", caster_pid), ("s", sim)):
        r = proc(pid) if pid else None
        if r is None:
            row += ["", "", "", ""] if name == "c" else ["", "", ""]
            continue
        ticks, rss, fds, thr = r
        cpu = ""
        if (name, pid) in prev:
            cpu = f"{100.0 * (ticks - prev[(name, pid)]) / HZ / 5:.0f}"
        prev[(name, pid)] = ticks
        row += [cpu, str(rss), str(fds)] + ([str(thr)] if name == "c" else [])
    m = machine()
    tot, idle = m[0] - pm[0], m[1] - pm[1]
    pm = m
    o = ours_ticks()
    row.append(f"{100.0 * (tot - idle) / max(tot, 1):.0f}")
    row.append(f"{100.0 * max(0, tot - idle - (o - po)) / max(tot, 1):.0f}")
    po = o
    row.append(f"{memavail():.0f}")
    hp = ":%04X" % int(port)
    n = 0
    for f in ("/proc/net/tcp", "/proc/net/tcp6"):
        try:
            for l in open(f).readlines()[1:]:
                x = l.split()
                if x[1].endswith(hp) and x[3] == "01":
                    n += 1
        except OSError:
            pass
    row.append(str(n))
    out.write(",".join(row) + "\n")
    out.flush()
    if not os.path.exists(f"/proc/{caster_pid}"):
        out.write("# caster disparu\n")
        out.flush()
        break
