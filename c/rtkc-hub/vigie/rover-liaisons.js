// SPDX-License-Identifier: AGPL-3.0-or-later
// Rover web (page /rover du hub, design Vigie) : liaisons avec le récepteur GNSS. Copie de
// crates/hub/static/rover-links.js (même interface RoverLinks, mêmes pilotes), dont les messages
// suivent la langue de la page (<html lang>). Mêmes choix que GNSS Master
// (USB, Bluetooth classique, Bluetooth basse consommation), dans le navigateur :
//
// - USB par câble OTG sur Android : WebUSB, avec les pilotes des adaptateurs courants des récepteurs
//   (CDC-ACM : u-blox F9P en USB natif, WCH CH343 et CH9102, ESP32-S3 ; Silicon Labs CP210x ;
//   WCH CH340/CH341 ; FTDI). Sur ordinateur, le système tient déjà ces adaptateurs : Web Serial.
// - Bluetooth classique (SPP : HC-05, HC-06, ESP32) et port série d'ordinateur : Web Serial.
// - Bluetooth basse consommation : Web Bluetooth, profils série courants (Nordic UART, HM-10,
//   Microchip Transparent UART, u-blox SPS).
//
// Toutes les liaisons ont la même forme : open(débit), write(octets) (file d'attente dans l'ordre,
// bornée), close(raison), ref() (pour la reprise sans nouvelle demande), et les rappels onData(octets)
// et onClose(raison). Les séquences de commande des pilotes reprennent celles de
// usb-serial-for-android (MIT) et du pilote Linux ; scripts/rover-pwa-check.mjs les essaie sur de
// faux appareils.
"use strict";

(function (global) {
  /** Messages en anglais quand la page l'est (le français est la langue des sources). */
  const EN = {
    "débit non pris en charge par le CH34x : ": "baud rate not supported by the CH34x: ",
    "débit trop faible pour le FTDI : ": "baud rate too low for the FTDI: ",
    "points d'accès USB introuvables": "USB endpoints not found",
    " refusée (": " refused (",
    "lecture USB 0x": "USB read 0x",
    "commande USB 0x": "USB command 0x",
    "liaison fermée": "link closed",
    "adaptateur inconnu": "unknown adapter",
    "adaptateur USB non reconnu (": "unrecognised USB adapter (",
    "adaptateur Prolific PL2303 : pas pris en charge ; utilisez un adaptateur FTDI, CP210x ou CH340/CH341": "Prolific PL2303 adapter: not supported; use an FTDI, CP210x or CH340/CH341 adapter",
    "écriture USB refusée (": "USB write refused (",
    "liaison USB perdue (": "USB link lost (",
    "détaché": "detached",
    "Bluetooth classique (SPP)": "Classic Bluetooth (SPP)",
    "port série USB ": "USB serial port ",
    "port série": "serial port",
    "liaison série perdue": "serial link lost",
    "appareil Bluetooth LE": "Bluetooth LE device",
    "aucun service série connu sur « ": "no known serial service on “",
    "cet appareil": "this device",
    " »": "”",
    "Bluetooth LE déconnecté": "Bluetooth LE disconnected",
    "USB (câble OTG)": "USB (OTG cable)",
    "WebUSB absent : Chrome ou Edge sur Android": "WebUSB missing: Chrome or Edge on Android",
    "Web Serial absent : Chrome récent sur Android": "Web Serial missing: recent Chrome on Android",
    "USB ou port série": "USB or serial port",
    "Web Serial absent : Chrome ou Edge sur ordinateur": "Web Serial missing: Chrome or Edge on a computer",
    "Bluetooth basse consommation (BLE)": "Bluetooth Low Energy (BLE)",
    "Web Bluetooth absent : Chrome ou Edge": "Web Bluetooth missing: Chrome or Edge",
    "page non sécurisée : ouvrir le rover en HTTPS": "insecure page: open the rover over HTTPS",
    "liaison inconnue : ": "unknown link: ",
  };
  const T = (fr) => {
    const d = global.document;
    const l = d && d.documentElement && d.documentElement.lang;
    return l && l.slice(0, 2) === "en" && EN[fr] ? EN[fr] : fr;
  };
  const hex4 = (n) => (n == null ? "????" : n.toString(16).padStart(4, "0"));
  /** Classe de service du profil série Bluetooth (SPP). */
  const SPP = "00001101-0000-1000-8000-00805f9b34fb";
  /**
   * Octets en attente au-delà desquels un envoi au récepteur est abandonné : des corrections
   * vieilles de plusieurs secondes ne servent plus (les messages de la passerelle sont des trames
   * RTCM entières : en sauter une ne corrompt pas les suivantes).
   */
  const MAX_PENDING = 8192;

  // ------------------------------------------------------------------ USB : calculs purs

  function le32(n) {
    return new Uint8Array([n & 0xff, (n >>> 8) & 0xff, (n >>> 16) & 0xff, (n >>> 24) & 0xff]);
  }

  /** Codage de ligne CDC (SET_LINE_CODING, 7 octets) : débit, 1 bit d'arrêt, sans parité, 8 bits. */
  function cdcLineCoding(baud) {
    const b = le32(baud);
    return new Uint8Array([b[0], b[1], b[2], b[3], 0, 0, 8]);
  }

  /**
   * Registres de débit d'un CH340/CH341 (0x1312 : facteur et diviseur, 0x0F2C : octet bas du
   * facteur). Le bit 7 du diviseur évite que le CH341A attende un paquet plein avant d'envoyer.
   */
  function ch34xBaud(baud) {
    let factor, divisor;
    if (baud === 921600) {
      divisor = 7;
      factor = 0xf300;
    } else {
      factor = Math.floor(1532620800 / baud);
      divisor = 3;
      while (factor > 0xfff0 && divisor > 0) {
        factor >>= 3;
        divisor--;
      }
      if (factor > 0xfff0) throw new Error(T("débit non pris en charge par le CH34x : ") + baud);
      factor = 0x10000 - factor;
    }
    divisor |= 0x80;
    return { r1312: (factor & 0xff00) | divisor, r0f2c: factor & 0xff };
  }

  /**
   * Diviseur de débit FTDI (horloge de 3 MHz, huitièmes codés sur les bits 14, 15 et 16) :
   * { value, index }. Les puces H et les puces à plusieurs ports veulent aussi le port (A = 1) dans
   * l'octet bas de l'index.
   */
  function ftdiBaud(baud, withPort) {
    let div, sub;
    if (baud >= 2500000) {
      div = 0;
      sub = 0;
    } else if (baud >= 1750000) {
      div = 1;
      sub = 0;
    } else {
      div = Math.floor(48000000 / baud);
      div = (div + 1) >> 1;
      sub = div & 7;
      div >>= 3;
      if (div > 0x3fff) throw new Error(T("débit trop faible pour le FTDI : ") + baud);
    }
    const frac = [[0, 0], [0xc000, 0], [0x8000, 0], [0, 1], [0x4000, 0], [0x4000, 1], [0x8000, 1], [0xc000, 1]][sub];
    let index = frac[1];
    if (withPort) index = (index << 8) | 1;
    return { value: div | frac[0], index };
  }

  /** Retire les deux octets d'état placés par le FTDI en tête de chaque paquet USB. */
  function ftdiStrip(bytes, packet) {
    const parts = [];
    let n = 0;
    for (let i = 0; i < bytes.length; i += packet) {
      const p = bytes.subarray(Math.min(i + 2, bytes.length), Math.min(i + packet, bytes.length));
      parts.push(p);
      n += p.length;
    }
    const out = new Uint8Array(n);
    let o = 0;
    for (const p of parts) {
      out.set(p, o);
      o += p.length;
    }
    return out;
  }

  function alt(iface) {
    return iface.alternate || (iface.alternates || [])[0] || { interfaceClass: -1, endpoints: [] };
  }

  function usbInterfaces(dev) {
    const c = dev.configuration || (dev.configurations || [])[0];
    return (c && c.interfaces) || [];
  }

  /** Pilote d'un appareil USB : "cdc", "cp210x", "ch34x", "ftdi", "pl2303" ou null. */
  function usbDriver(dev) {
    // Une interface de données CDC suffit : u-blox, CH343, CH9102, ESP32-S3, Septentrio…
    if (usbInterfaces(dev).some((i) => alt(i).interfaceClass === 0x0a)) return "cdc";
    switch (dev.vendorId) {
      case 0x10c4: return "cp210x";
      case 0x1a86: return "ch34x";
      case 0x0403: return "ftdi";
      case 0x067b: return "pl2303";
      default: return null;
    }
  }

  const DRIVER_NAMES = {
    cdc: "CDC-ACM", cp210x: "Silicon Labs CP210x", ch34x: "WCH CH340/CH341", ftdi: "FTDI",
    pl2303: "Prolific PL2303",
  };

  /** Appareils proposés par la demande WebUSB. */
  const USB_FILTERS = [
    { vendorId: 0x1546 }, // u-blox
    { vendorId: 0x10c4 }, // Silicon Labs
    { vendorId: 0x1a86 }, // WCH
    { vendorId: 0x0403 }, // FTDI
    { vendorId: 0x067b }, // Prolific (signalé non pris en charge)
    { vendorId: 0x303a }, // Espressif
    { classCode: 0x02 }, // tout appareil de classe communication (CDC)
  ];

  function bulkEndpoints(iface) {
    const eps = alt(iface).endpoints || [];
    const i = eps.find((e) => e.type === "bulk" && e.direction === "in");
    const o = eps.find((e) => e.type === "bulk" && e.direction === "out");
    if (!i || !o) throw new Error(T("points d'accès USB introuvables"));
    return { in: i.endpointNumber, out: o.endpointNumber, packet: i.packetSize || 64 };
  }

  async function vendorOut(d, recipient, request, value, index, data) {
    const r = await d.controlTransferOut({ requestType: "vendor", recipient, request, value, index }, data);
    if (!r || r.status !== "ok") {
      throw new Error(T("commande USB 0x") + request.toString(16) + T(" refusée (") + (r && r.status) + ")");
    }
  }

  async function vendorIn(d, recipient, request, value, index, length) {
    const r = await d.controlTransferIn({ requestType: "vendor", recipient, request, value, index }, length);
    if (!r || r.status !== "ok") {
      throw new Error(T("lecture USB 0x") + request.toString(16) + T(" refusée (") + (r && r.status) + ")");
    }
    return r.data;
  }

  async function ch34xSetBaud(d, baud) {
    const b = ch34xBaud(baud);
    await vendorOut(d, "device", 0x9a, 0x1312, b.r1312);
    await vendorOut(d, "device", 0x9a, 0x0f2c, b.r0f2c);
  }

  /** Mise en route de chaque pilote : débit, 8 bits, sans parité, 1 bit d'arrêt, DTR et RTS levés. */
  const INIT = {
    async cdc(d, baud, comm) {
      if (comm == null) return;
      const setup = (request, value) => ({ requestType: "class", recipient: "interface", request, value, index: comm });
      // Un récepteur en USB natif ignore souvent le débit : un refus n'empêche pas la liaison.
      await d.controlTransferOut(setup(0x20, 0), cdcLineCoding(baud)).catch(() => null); // SET_LINE_CODING
      await d.controlTransferOut(setup(0x22, 0x0003)).catch(() => null); // SET_CONTROL_LINE_STATE
    },
    async cp210x(d, baud, ifn) {
      await vendorOut(d, "interface", 0x00, 0x0001, ifn); // IFC_ENABLE
      await vendorOut(d, "interface", 0x07, 0x0303, ifn); // SET_MHS : DTR et RTS
      await vendorOut(d, "interface", 0x1e, 0, ifn, le32(baud)); // SET_BAUDRATE
      await vendorOut(d, "interface", 0x03, 0x0800, ifn); // SET_LINE_CTL : 8N1
    },
    async ch34x(d, baud) {
      await vendorIn(d, "device", 0x5f, 0, 0, 2); // version de la puce
      await vendorOut(d, "device", 0xa1, 0, 0); // mise en route de la liaison série
      await ch34xSetBaud(d, baud);
      await vendorIn(d, "device", 0x95, 0x2518, 0, 2);
      await vendorOut(d, "device", 0x9a, 0x2518, 0x00c3); // réception, émission, 8 bits
      await vendorIn(d, "device", 0x95, 0x0706, 0, 2);
      await vendorOut(d, "device", 0xa1, 0x501f, 0xd90a);
      await ch34xSetBaud(d, baud);
      await vendorOut(d, "device", 0xa4, ~(0x20 | 0x40) & 0xffff, 0); // DTR et RTS (actifs à 0)
      await vendorIn(d, "device", 0x95, 0x0706, 0, 2);
    },
    async ftdi(d, baud) {
      const withPort = [7, 8, 9].includes(d.deviceVersionMajor) || usbInterfaces(d).length > 1;
      await vendorOut(d, "device", 0x00, 0x0000, 1); // RESET
      await vendorOut(d, "device", 0x01, 0x0303, 1); // MODEM_CTRL : DTR et RTS
      const b = ftdiBaud(baud, withPort);
      await vendorOut(d, "device", 0x03, b.value, b.index); // SET_BAUD_RATE
      await vendorOut(d, "device", 0x04, 0x0008, 1); // SET_DATA : 8N1
    },
  };

  // ------------------------------------------------------------------ file d'envoi commune

  function initQueue(link) {
    link.queue = Promise.resolve();
    link.pending = 0;
    link.dropped = 0;
    link.isOpen = false;
    link.onData = null;
    link.onClose = null;
  }

  /** Envoi dans l'ordre ; rend false si l'envoi est abandonné (file pleine). */
  function enqueue(link, bytes, send) {
    if (link.pending + bytes.length > MAX_PENDING && link.pending > 0) {
      link.dropped += bytes.length;
      return Promise.resolve(false);
    }
    link.pending += bytes.length;
    const p = link.queue.then(() => {
      if (!link.isOpen) throw new Error(T("liaison fermée"));
      return send(bytes);
    });
    const done = p.then(
      () => { link.pending -= bytes.length; return true; },
      (e) => { link.pending -= bytes.length; throw e; },
    );
    link.queue = done.catch(() => {});
    return done;
  }

  // ------------------------------------------------------------------ USB (WebUSB)

  class UsbSerial {
    constructor(device) {
      initQueue(this);
      this.dev = device;
      this.kind = "usb";
      this.driver = usbDriver(device);
      this.claimed = [];
    }

    get label() {
      const name = this.dev.productName || "USB " + hex4(this.dev.vendorId) + ":" + hex4(this.dev.productId);
      return name + " (" + (DRIVER_NAMES[this.driver] || T("adaptateur inconnu")) + ")";
    }

    ref() {
      return { vendorId: this.dev.vendorId, productId: this.dev.productId, serialNumber: this.dev.serialNumber || "" };
    }

    async open(baud) {
      if (!this.driver) {
        throw new Error(T("adaptateur USB non reconnu (") + hex4(this.dev.vendorId) + ":" + hex4(this.dev.productId) + ")");
      }
      if (this.driver === "pl2303") {
        throw new Error(T("adaptateur Prolific PL2303 : pas pris en charge ; utilisez un adaptateur FTDI, CP210x ou CH340/CH341"));
      }
      const d = this.dev;
      await d.open();
      try {
        if (!d.configuration) await d.selectConfiguration(1);
        const ifs = d.configuration.interfaces;
        let data, ctl = null;
        if (this.driver === "cdc") {
          data = ifs.find((i) => alt(i).interfaceClass === 0x0a);
          const comm = ifs.find((i) => alt(i).interfaceClass === 0x02);
          if (comm) {
            await d.claimInterface(comm.interfaceNumber);
            this.claimed.push(comm.interfaceNumber);
            ctl = comm.interfaceNumber;
          }
        } else {
          data = ifs[0];
          ctl = data.interfaceNumber;
        }
        await d.claimInterface(data.interfaceNumber);
        this.claimed.push(data.interfaceNumber);
        this.ep = bulkEndpoints(data);
        await INIT[this.driver](d, baud, ctl);
      } catch (e) {
        await this.release();
        throw e;
      }
      this.isOpen = true;
      this.readLoop();
    }

    async readLoop() {
      const size = this.ep.packet * 16;
      while (this.isOpen) {
        let r;
        try {
          r = await this.dev.transferIn(this.ep.in, size);
        } catch (e) {
          this.lost(e);
          return;
        }
        if (!this.isOpen) return;
        if (r.status === "stall") {
          try {
            await this.dev.clearHalt("in", this.ep.in);
          } catch (e) {
            this.lost(e);
            return;
          }
          continue;
        }
        if (!r.data || !r.data.byteLength) continue;
        let bytes = new Uint8Array(r.data.buffer.slice(r.data.byteOffset, r.data.byteOffset + r.data.byteLength));
        if (this.driver === "ftdi") bytes = ftdiStrip(bytes, this.ep.packet);
        if (bytes.length && this.onData) this.onData(bytes);
      }
    }

    write(bytes) {
      return enqueue(this, bytes, async (b) => {
        const r = await this.dev.transferOut(this.ep.out, b);
        if (!r || r.status !== "ok") throw new Error(T("écriture USB refusée (") + (r && r.status) + ")");
      });
    }

    lost(e) {
      if (this.isOpen) this.close(T("liaison USB perdue (") + ((e && e.message) || e) + ")");
    }

    async release() {
      for (const n of this.claimed.splice(0)) {
        try { await this.dev.releaseInterface(n); } catch (e) { /* déjà libérée ou appareil parti */ }
      }
      try { await this.dev.close(); } catch (e) { /* déjà fermé */ }
    }

    async close(reason) {
      if (!this.isOpen) return;
      this.isOpen = false;
      if (this.driver === "cp210x") {
        await vendorOut(this.dev, "interface", 0x00, 0x0000, this.claimed[0]).catch(() => {});
      }
      await this.release();
      if (this.onClose) this.onClose(reason || T("détaché"));
    }
  }

  // ------------------------------------------------------------------ Web Serial

  class SerialLink {
    constructor(port, kind) {
      initQueue(this);
      this.port = port;
      this.kind = kind || "serial";
    }

    info() {
      return (this.port.getInfo && this.port.getInfo()) || {};
    }

    get label() {
      const i = this.info();
      if (i.bluetoothServiceClassId) return T("Bluetooth classique (SPP)");
      if (i.usbVendorId != null) return T("port série USB ") + hex4(i.usbVendorId) + ":" + hex4(i.usbProductId);
      return T("port série");
    }

    ref() {
      return { port: this.port, info: this.info() };
    }

    async open(baud) {
      await this.port.open({ baudRate: baud, bufferSize: 65536 });
      this.writer = this.port.writable.getWriter();
      this.isOpen = true;
      this.readLoop();
    }

    async readLoop() {
      while (this.isOpen && this.port.readable) {
        const reader = this.port.readable.getReader();
        this.reader = reader;
        try {
          for (;;) {
            const { value, done } = await reader.read();
            if (done) break;
            if (value && value.length && this.onData) this.onData(value);
          }
        } catch (e) {
          // Erreur passagère (débordement, trame) : un nouveau flux est rendu ; perte : readable nul.
        } finally {
          try { reader.releaseLock(); } catch (e) { /* déjà libéré */ }
        }
      }
      if (this.isOpen) this.close(T("liaison série perdue"));
    }

    write(bytes) {
      return enqueue(this, bytes, (b) => this.writer.write(b));
    }

    async close(reason) {
      if (!this.isOpen) return;
      this.isOpen = false;
      try { if (this.reader) await this.reader.cancel(); } catch (e) { /* déjà fermé */ }
      try { if (this.reader) this.reader.releaseLock(); } catch (e) { /* déjà libéré */ }
      try { if (this.writer) this.writer.releaseLock(); } catch (e) { /* déjà libéré */ }
      try { await this.port.close(); } catch (e) { /* déjà fermé ou parti */ }
      if (this.onClose) this.onClose(reason || T("détaché"));
    }
  }

  // ------------------------------------------------------------------ Bluetooth basse consommation

  /** Profils série BLE courants : service, caractéristique notifiée (récepteur → téléphone), écrite. */
  const BLE_PROFILES = [
    {
      name: "Nordic UART",
      service: "6e400001-b5a3-f393-e0a9-e50e24dcca9e",
      notify: "6e400003-b5a3-f393-e0a9-e50e24dcca9e",
      write: "6e400002-b5a3-f393-e0a9-e50e24dcca9e",
    },
    {
      name: "HM-10 / CC254x",
      service: "0000ffe0-0000-1000-8000-00805f9b34fb",
      notify: "0000ffe1-0000-1000-8000-00805f9b34fb",
      write: "0000ffe1-0000-1000-8000-00805f9b34fb",
    },
    {
      name: "Microchip Transparent UART",
      service: "49535343-fe7d-4ae5-8fa9-9fafd205e455",
      notify: "49535343-1e4d-4bd9-ba61-23c647249616",
      write: "49535343-8841-43f4-a8d4-ecbe34729bb3",
    },
    {
      name: "u-blox SPS",
      service: "2456e1b9-26e2-8f83-e744-f34f01e9d701",
      notify: "2456e1b9-26e2-8f83-e744-f34f01e9d703",
      write: "2456e1b9-26e2-8f83-e744-f34f01e9d703",
    },
  ];

  class BleSerial {
    /** chunk : octets par écriture (20 tient dans le MTU minimal de 23). */
    constructor(device, chunk) {
      initQueue(this);
      this.dev = device;
      this.kind = "ble";
      this.chunk = chunk > 0 ? chunk : 20;
    }

    get label() {
      return (this.dev.name || T("appareil Bluetooth LE")) + (this.profile ? " (" + this.profile.name + ")" : "");
    }

    ref() {
      return { device: this.dev, chunk: this.chunk };
    }

    async open() {
      const server = await this.dev.gatt.connect();
      let svc = null;
      for (const p of BLE_PROFILES) {
        try {
          svc = await server.getPrimaryService(p.service);
          this.profile = p;
          break;
        } catch (e) {
          // profil absent : le suivant
        }
      }
      if (!svc) {
        try { this.dev.gatt.disconnect(); } catch (e) { /* déjà déconnecté */ }
        throw new Error(T("aucun service série connu sur « ") + (this.dev.name || T("cet appareil")) + T(" »"));
      }
      const p = this.profile;
      this.tx = await svc.getCharacteristic(p.notify);
      this.rx = p.write === p.notify ? this.tx : await svc.getCharacteristic(p.write);
      this.noResponse = !!(this.rx.properties && this.rx.properties.writeWithoutResponse);
      this.onValue = (ev) => {
        const v = ev.target.value;
        if (v && v.byteLength && this.onData) {
          this.onData(new Uint8Array(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength)));
        }
      };
      this.tx.addEventListener("characteristicvaluechanged", this.onValue);
      await this.tx.startNotifications();
      this.onGone = () => {
        if (this.isOpen) this.close(T("Bluetooth LE déconnecté"));
      };
      this.dev.addEventListener("gattserverdisconnected", this.onGone);
      this.isOpen = true;
    }

    write(bytes) {
      return enqueue(this, bytes, async (b) => {
        for (let i = 0; i < b.length; i += this.chunk) {
          if (!this.isOpen) throw new Error(T("liaison fermée"));
          const part = b.slice(i, i + this.chunk);
          if (this.noResponse) await this.rx.writeValueWithoutResponse(part);
          else await this.rx.writeValueWithResponse(part);
        }
      });
    }

    async close(reason) {
      if (!this.isOpen) return;
      this.isOpen = false;
      try { this.dev.removeEventListener("gattserverdisconnected", this.onGone); } catch (e) { /* rien */ }
      try { this.tx.removeEventListener("characteristicvaluechanged", this.onValue); } catch (e) { /* rien */ }
      try { if (this.dev.gatt.connected) await this.tx.stopNotifications(); } catch (e) { /* déjà arrêtées */ }
      try { this.dev.gatt.disconnect(); } catch (e) { /* déjà déconnecté */ }
      if (this.onClose) this.onClose(reason || T("détaché"));
    }
  }

  // ------------------------------------------------------------------ choix et demande d'une liaison

  /** Ce que permet ce navigateur. */
  function platform(nav, secure) {
    const n = nav || {};
    const ua = n.userAgent || "";
    const uad = n.userAgentData || {};
    return {
      android: /Android/i.test(ua) || /Android/i.test(uad.platform || ""),
      webusb: !!n.usb,
      serial: !!n.serial,
      bluetooth: !!n.bluetooth,
      secure: secure !== false,
    };
  }

  /** Liaisons proposées, comme dans GNSS Master, avec la raison quand l'une est impossible ici. */
  function linkKinds(pf) {
    const k = [];
    if (pf.android) {
      k.push({ id: "usb", label: T("USB (câble OTG)"), ok: pf.webusb, why: T("WebUSB absent : Chrome ou Edge sur Android") });
      k.push({ id: "bt", label: T("Bluetooth classique (SPP)"), ok: pf.serial, why: T("Web Serial absent : Chrome récent sur Android") });
    } else {
      k.push({ id: "serial", label: T("USB ou port série"), ok: pf.serial, why: T("Web Serial absent : Chrome ou Edge sur ordinateur") });
      k.push({ id: "bt", label: T("Bluetooth classique (SPP)"), ok: pf.serial, why: T("Web Serial absent : Chrome ou Edge sur ordinateur") });
    }
    k.push({ id: "ble", label: T("Bluetooth basse consommation (BLE)"), ok: pf.bluetooth, why: T("Web Bluetooth absent : Chrome ou Edge") });
    if (!pf.secure) {
      for (const x of k) {
        x.ok = false;
        x.why = T("page non sécurisée : ouvrir le rover en HTTPS");
      }
    }
    return k;
  }

  /** Demande à l'utilisateur l'appareil de la liaison choisie (fenêtre du navigateur). */
  async function requestLink(kind, opts, nav) {
    const n = nav || global.navigator;
    const o = opts || {};
    if (kind === "usb") return new UsbSerial(await n.usb.requestDevice({ filters: USB_FILTERS }));
    if (kind === "serial") return new SerialLink(await n.serial.requestPort(), "serial");
    if (kind === "bt") {
      let port;
      try {
        port = await n.serial.requestPort({
          filters: [{ bluetoothServiceClassId: SPP }],
          allowedBluetoothServiceClassIds: [SPP],
        });
      } catch (e) {
        // Navigateur sans filtre Bluetooth : liste complète.
        if (e && e.name === "TypeError") port = await n.serial.requestPort();
        else throw e;
      }
      return new SerialLink(port, "bt");
    }
    if (kind === "ble") {
      const services = BLE_PROFILES.map((p) => p.service);
      const req = o.all
        ? { acceptAllDevices: true, optionalServices: services }
        : { filters: services.map((s) => ({ services: [s] })), optionalServices: services };
      return new BleSerial(await n.bluetooth.requestDevice(req), o.chunk);
    }
    throw new Error(T("liaison inconnue : ") + kind);
  }

  function sameInfo(a, b) {
    return (a.usbVendorId || 0) === (b.usbVendorId || 0) &&
      (a.usbProductId || 0) === (b.usbProductId || 0) &&
      (a.bluetoothServiceClassId || "") === (b.bluetoothServiceClassId || "");
  }

  /**
   * Liaison déjà autorisée, pour une reprise sans nouvelle demande : même appareil USB, même port
   * série (ou le seul port de même identité revenu après débranchement), même appareil BLE.
   */
  async function findGranted(kind, ref, nav) {
    const n = nav || global.navigator;
    if (!ref) return null;
    if (kind === "usb" && n.usb) {
      const list = await n.usb.getDevices();
      const d = list.find((x) => x.vendorId === ref.vendorId && x.productId === ref.productId &&
        (x.serialNumber || "") === (ref.serialNumber || ""));
      return d ? new UsbSerial(d) : null;
    }
    if ((kind === "bt" || kind === "serial") && n.serial) {
      const ports = await n.serial.getPorts();
      if (ports.includes(ref.port)) return new SerialLink(ref.port, kind);
      const same = ports.filter((p) => sameInfo((p.getInfo && p.getInfo()) || {}, ref.info || {}));
      return same.length === 1 ? new SerialLink(same[0], kind) : null;
    }
    if (kind === "ble" && ref.device) return new BleSerial(ref.device, ref.chunk);
    return null;
  }

  global.RoverLinks = {
    SPP, MAX_PENDING, USB_FILTERS, BLE_PROFILES, DRIVER_NAMES,
    cdcLineCoding, ch34xBaud, ftdiBaud, ftdiStrip, usbDriver,
    UsbSerial, SerialLink, BleSerial,
    platform, linkKinds, requestLink, findGranted,
  };
})(typeof globalThis !== "undefined" ? globalThis : this);
