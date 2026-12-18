// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 Charles Vestal
//
// The files on an FM-1's microSD card over WebMIDI: any fm1-base firmware built with card_files = true (device/files.c;
// tools/fm1_files.py is the same for Python). One request at a time in the update protocol's framing, each answered with
// its cmd; a file written goes to NAME.part, is checked (its size and CRC-32 as the FM-1 reads them) and then renamed.
//   const card = await findCard(midi);       // the first FM-1 that answers, or null
//   await card.sync([{ name, data }], "/FM1/X/FACTORY", (name, i, n) => ...);   // what is missing or different
//   card.close();
// or new CardFiles(link) on a link a page has already (send(bytes), read(ms) -> a SysEx message or null: the backup
// page's).
// The same calls on a drive plugged into this computer (the card in a card reader, the m-card in its drive mode, the USB
// drive an fm1-base firmware reads with usb_drive = true): DriveFiles, in Chrome and Edge (the File System Access API)
//   const card = await chooseDrive();        // the user picks the drive's top folder: a DriveFiles, or null

import { pairs, IS_BLUETOOTH, usualName } from "./fm1ports.js";

// the update protocol's framing and zlib's CRC-32, its own (a page may inline this file alone, in a function)
function cfFrame(cmd, body) {
  let s = 0;
  for (const b of body) s += b;
  const m = [0x00, 0x59, cmd, body.length & 0xFF, body.length >> 8, 0, ...body, ~s & 0xFF], out = [0xF0];
  let acc = 0, nb = 0;
  for (const b of m) {
    acc |= b << nb; nb += 8;
    while (nb >= 7) { out.push(acc & 0x7F); acc >>= 7; nb -= 7; }
  }
  if (nb) out.push(acc & 0x7F);
  out.push(0xF7);
  return out;
}
function cfParse(pkt) {
  if (pkt[0] !== 0xF0 || pkt[pkt.length - 1] !== 0xF7) return null;
  const u = [];
  let acc = 0, nb = 0;
  for (let i = 1; i < pkt.length - 1; i++) {
    acc |= (pkt[i] & 0x7F) << nb; nb += 7;
    if (nb >= 8) { u.push(acc & 0xFF); acc >>= 8; nb -= 8; }
  }
  if (u.length < 7 || u[0] !== 0 || u[1] !== 0x59) return null;
  const n = u[3] | (u[4] << 8) | (u[5] << 16);
  if (u.length !== 7 + n) return null;
  let s = 0;
  for (let i = 6; i < 6 + n; i++) s += u[i];
  return (~s & 0xFF) === u[6 + n] ? { cmd: u[2], body: u.slice(6, 6 + n) } : null;
}
export function cfCrc32(d) {
  let c = 0xFFFFFFFF;
  for (const b of d) {
    c ^= b;
    for (let k = 0; k < 8; k++) c = c & 1 ? (c >>> 1) ^ 0xEDB88320 : c >>> 1;
  }
  return (c ^ 0xFFFFFFFF) >>> 0;
}

const STAT_WAIT = 300000;                     // (a stat's CRC: ~1.5 s a MB on the card; a 100 MB file ~150 s)
export const CF = { LIST: 0x70, STAT: 0x71, READ: 0x72, WRITE: 0x73, DELETE: 0x74, RENAME: 0x75, MKDIR: 0x76, SREAD: 0x77, SDATA: 0x78 };
export const CF_E = { CARD: 1, NONE: 2, IO: 3, BAD: 4, OFFSET: 5, EXISTS: 6 };
const WHY = { 1: "There's no card in the FM-1.", 2: "No such file or folder on the card.",
              3: "The FM-1 couldn't read or write its card.", 4: "The FM-1 didn't understand the request.",
              5: "A piece went missing.", 6: "A file or folder is in the way on the card." };
const WRITE_MAX = 500;
// a request's body, at most: the FM-1 takes a SysEx of up to 648 bytes (felucca-bsp usb.c FELUCCA_SX_IN, an M-UPGRADE
// frame), 7-bit packed with 7 bytes of framing, so 640 * 7 / 8 - 7 = 553; 540 with room to spare. A longer one is
// dropped without an answer (a long path's 500-byte writes timed out, 2026-12-07)
const BODY_MAX = 540;
const enc = new TextEncoder(), dec = new TextDecoder();
const z = (path) => [...enc.encode(path), 0];
const le32 = (v) => [v & 0xFF, (v >>> 8) & 0xFF, (v >>> 16) & 0xFF, (v >>> 24) & 0xFF];
const rd32 = (b, o) => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;

export class CardError extends Error {
  constructor(status, msg) { super(msg); this.status = status; }
}

// a Web MIDI port pair as a link: send(bytes), read(ms) -> the next SysEx message or null
export class PortLink {
  constructor(input, output) {
    this.input = input; this.output = output; this.q = []; this.waiting = null;
    input.onmidimessage = (ev) => {
      if (ev.data[0] !== 0xF0) return;
      if (this.waiting) { const w = this.waiting; this.waiting = null; w([...ev.data]); } else this.q.push([...ev.data]);
    };
  }
  send(d) { this.output.send(d); }
  read(ms) {
    if (this.q.length) return Promise.resolve(this.q.shift());
    return new Promise((resolve) => {
      const t = setTimeout(() => { this.waiting = null; resolve(null); }, Math.max(0, ms));
      this.waiting = (d) => { clearTimeout(t); resolve(d); };
    });
  }
  close() { this.input.onmidimessage = null; }
}

export class CardFiles {
  constructor(link, timeout = 3000) { this.link = link; this.timeout = timeout; }
  close() { if (this.link.close) this.link.close(); }

  // one request -> its answer's body (status first); sent again once when no answer comes. A stat reads the whole
  // file for its CRC (~1.5 s a MB): it waits STAT_WAIT and is never sent again, so no second stat holds up the
  // requests after it (a rename sent twice behind one deleted the file it had just made). wait: how long to wait for
  // the answer instead (findCard's probe: a firmware without card files never answers it)
  async ask(cmd, body, wait) {
    if (body.length > BODY_MAX) throw new CardError(CF_E.BAD, "The request is too long for the FM-1.");
    const sent = cfFrame(cmd, body), echo = (p) => p.length === sent.length && p.every((b, i) => b === sent[i]);
    if (this.link.q) this.link.q.length = 0;   // (an earlier request's late answer: never taken for this one's)
    const once = cmd === CF.STAT;
    for (let t = 0; t < (once ? 1 : 2); t++) {
      this.link.send(sent);
      for (const end = Date.now() + (wait ?? (once ? Math.max(this.timeout, STAT_WAIT) : this.timeout)); Date.now() < end;) {
        const p = await this.link.read(end - Date.now());
        if (!p) break;
        if (echo(p)) continue;                // (a loopback port, macOS's IAC Driver say: the request itself, not an answer)
        const f = cfParse(p);
        if (f && f.cmd === cmd && f.body.length) {
          // (asked twice, as the FM-1 was busy: both are answered, and the second one is not the next request's)
          if (t) while (await this.link.read(300));
          return f.body;
        }
      }
    }
    throw new CardError(-1, "The FM-1 doesn't answer. Its firmware may not have card files.");
  }
  ok(a) {
    if (a[0]) throw new CardError(a[0], WHY[a[0]] || `The card answered ${a[0]}.`);
    return a;
  }
  async ls(path = "/") {                      // [{ name, folder, size, date }]
    const out = [];
    for (let skip = 0, again = 0; ;) {
      const a = this.ok(await this.ask(CF.LIST, [skip & 0xFF, skip >> 8, ...z(path)]));
      const next = a[1] | a[2] << 8;
      if (skip && next === skip && again++ < 20) continue;   // (the page before this one, answered again)
      let k = 3;
      while (k + 9 < a.length) {
        const end = a.indexOf(0, k + 9);
        out.push({ name: dec.decode(Uint8Array.from(a.slice(k + 9, end))), folder: !!(a[k] & 1), size: rd32(a, k + 1), date: rd32(a, k + 5) });
        k = end + 1;
      }
      if (next === 0xFFFF) return out;
      skip = next;
    }
  }
  async stat(path) {                          // { folder, size, date, crc }, or null when it is not there
    const a = await this.ask(CF.STAT, z(path));   // (the CRC always: the FM-1 reads the file for it)
    if (a[0] === CF_E.NONE) return null;
    this.ok(a);
    return { folder: !!(a[1] & 1), size: rd32(a, 2), date: rd32(a, 6), crc: rd32(a, 10) };
  }
  async read(path, onPart) {
    const st = await this.stat(path);
    if (!st || st.folder) throw new CardError(CF_E.NONE, WHY[2]);
    const out = new Uint8Array(st.size);
    let at = 0;
    for (;;) {
      const a = this.ok(await this.ask(CF.READ, [...le32(at), ...z(path)]));
      if (rd32(a, 1) !== at || at + a.length - 5 > st.size) throw new CardError(-1, WHY[5]);
      out.set(a.slice(5), at);
      at += a.length - 5;
      if (onPart) onPart(at, st.size);
      if (a.length - 5 < 120) break;
    }
    if (at !== st.size || cfCrc32(out) !== st.crc) throw new CardError(-1, "The file arrived damaged. Try again.");
    return out;
  }
  // a file's bytes at the FM-1's full pace (its streamed read, 0x77: frames of a sector each, back to back, then the
  // answer; device/files.c). size: the file's (from ls; looked up there when not given: a stat would read the whole
  // file for its CRC). A piece lost on the way is asked for again from where it starts. A firmware without the
  // streamed read: read() instead
  async readFast(path, size, onPart) {
    if (size == null) {
      const cut = path.lastIndexOf("/"), name = path.slice(cut + 1);
      const e = (await this.ls(path.slice(0, cut) || "/")).find((x) => x.name === name && !x.folder);
      if (!e) throw new CardError(CF_E.NONE, WHY[2]);
      size = e.size;
    }
    const out = new Uint8Array(size), have = new Uint8Array(Math.ceil(size / 512));
    let from = 0, tries = 0, got = 0;
    if (this.link.q) this.link.q.length = 0;
    while (from < size) {
      this.link.send(cfFrame(CF.SREAD, [...le32(from), ...le32(0), ...z(path)]));
      let done = null;
      for (;;) {
        const p = await this.link.read(got ? 2000 : this.timeout);
        if (!p) break;
        const f = cfParse(p);
        if (!f) continue;
        if (f.cmd === CF.SDATA && f.body.length > 4) {
          const at = rd32(f.body, 0), d = f.body.subarray ? f.body.subarray(4) : f.body.slice(4);
          if (at + d.length > size || at % 512) continue;
          out.set(d, at);
          if (!have[at / 512]) { have[at / 512] = 1; got += d.length; if (onPart) onPart(got, size); }
        } else if (f.cmd === CF.SREAD) { done = f.body; break; }
      }
      if (!done && !got) return this.read(path, onPart);   // (an older firmware: never answers 0x77)
      if (done) this.ok(done);
      const next = have.indexOf(0);
      if (next < 0) break;
      if (next * 512 === from && ++tries > 3) throw new CardError(-1, WHY[5]);
      from = next * 512;
    }
    return out;
  }
  async write(path, data, onPart) {
    const part = enc.encode(path + ".part");
    const room = Math.min(WRITE_MAX, BODY_MAX - 5 - part.length);   // (a long path: shorter pieces)
    if (part.length > 250 || room < 64) throw new CardError(CF_E.BAD, "The file's name and folders are too long.");
    for (let off = 0; ;) {
      const chunk = data.subarray(off, off + room);
      const a = await this.ask(CF.WRITE, [...le32(off), part.length, ...part, ...chunk]);
      if (!(a[0] === CF_E.OFFSET && a.length >= 5 && rd32(a, 1) === off + chunk.length)) this.ok(a);   // (an answer lost: written)
      off += chunk.length;
      if (onPart) onPart(off, data.length);
      if (off >= data.length) break;
    }
    const st = await this.stat(path + ".part");
    if (!st || st.size !== data.length || st.crc !== cfCrc32(data)) throw new CardError(-1, "The file on the card isn't what was sent. Try again.");
    await this.rename(path + ".part", path);
  }
  async delete(path) { this.ok(await this.ask(CF.DELETE, z(path))); }
  async rename(from, to) { this.ok(await this.ask(CF.RENAME, [...z(from), ...z(to)])); }
  async mkdir(path) { this.ok(await this.ask(CF.MKDIR, z(path))); }
  // files [{ name, data }] into the card's folder when missing or different -> the names written
  async sync(files, folder, onFile) {
    await this.mkdir(folder);
    const done = [];
    for (let i = 0; i < files.length; i++) {
      const { name, data } = files[i], path = folder.replace(/\/$/, "") + "/" + name;
      if (onFile) onFile(name, i, files.length);
      const st = await this.stat(path, true);
      if (st && !st.folder && st.size === data.length && st.crc === cfCrc32(data)) continue;
      await this.write(path, data);
      done.push(name);
    }
    return done;
  }
}

// a drive on this computer, with CardFiles' calls. root: a FileSystemDirectoryHandle, the drive's top folder; top: a
// folder name the user may have picked instead of the drive's top (paths starting with it then start inside it, as
// "/samples/x.wav" in the samples folder itself). stat's CRC is read only when asked for (crc true): a drive's files
// are read whole for it. Writes are the browser's own: a swap file, in place when closed
const fatDate = (ms) => {                     // (CardFiles' dates: FAT, date << 16 | time)
  const d = new Date(ms);
  return ((d.getFullYear() - 1980) << 25 | (d.getMonth() + 1) << 21 | d.getDate() << 16 |
          d.getHours() << 11 | d.getMinutes() << 5 | d.getSeconds() >> 1) >>> 0;
};
export class DriveFiles {
  constructor(root, top = "") { this.root = root; this.inside = !!top && root.name.toLowerCase() === top.toLowerCase(); this.top = top; }
  close() {}
  async dir(path, create) {
    let d = this.root;
    const parts = path.split("/").filter(Boolean);
    if (this.inside && parts[0] && parts[0].toLowerCase() === this.top.toLowerCase()) parts.shift();
    try {
      for (const p of parts) d = await d.getDirectoryHandle(p, { create });
    } catch (e) {
      throw new CardError(e && e.name === "NotFoundError" ? CF_E.NONE : CF_E.IO, e && e.name === "NotFoundError" ? WHY[2] : `The drive: ${e.message || e}`);
    }
    return d;
  }
  split(path) { const i = path.lastIndexOf("/"); return [path.slice(0, i), path.slice(i + 1)]; }
  async file(path, create) {
    const [at, n] = this.split(path), d = await this.dir(at, create);
    try { return await d.getFileHandle(n, { create }); }
    catch (e) { throw new CardError(CF_E.NONE, WHY[2]); }
  }
  async ls(path = "/") {
    const out = [];
    for await (const [name, h] of (await this.dir(path, false)).entries()) {
      if (h.kind === "directory") { out.push({ name, folder: true, size: 0, date: 0 }); continue; }
      const f = await h.getFile();
      out.push({ name, folder: false, size: f.size, date: fatDate(f.lastModified) });
    }
    return out;
  }
  async stat(path, crc = false) {
    const [at, n] = this.split(path);
    let d;
    try { d = await this.dir(at, false); } catch (_) { return null; }
    if (!n) return { folder: true, size: 0, date: 0, crc: 0 };
    try {
      const f = await (await d.getFileHandle(n)).getFile();
      return { folder: false, size: f.size, date: fatDate(f.lastModified), crc: crc ? cfCrc32(new Uint8Array(await f.arrayBuffer())) : undefined };
    } catch (_) {}
    try { await d.getDirectoryHandle(n); return { folder: true, size: 0, date: 0, crc: 0 }; } catch (_) { return null; }
  }
  async read(path, onPart) {
    const f = await (await this.file(path, false)).getFile(), out = new Uint8Array(await f.arrayBuffer());
    if (onPart) onPart(out.length, out.length);
    return out;
  }
  async write(path, data, onPart) {
    const w = await (await this.file(path, true)).createWritable();
    await w.write(data);
    await w.close();
    if (onPart) onPart(data.length, data.length);
  }
  async delete(path) {
    const [at, n] = this.split(path);
    try { await (await this.dir(at, false)).removeEntry(n, { recursive: true }); }
    catch (e) { throw e instanceof CardError ? e : new CardError(CF_E.NONE, WHY[2]); }
  }
  async rename(from, to) {                    // (a file: copied, then the old one deleted)
    await this.write(to, await this.read(from));
    await this.delete(from);
  }
  async mkdir(path) { await this.dir(path, true); }
}
DriveFiles.prototype.sync = CardFiles.prototype.sync;

// the user picks a drive's top folder (a user's click must lead here): a DriveFiles, null when they cancelled, or
// a CardError when the browser can't (no File System Access: not Chrome or Edge). id: the picker remembers where it was
export async function chooseDrive(top = "", id = "fm1-card") {
  if (!globalThis.showDirectoryPicker) throw new CardError(-2, "This browser can't write to a drive. Use Chrome or Edge.");
  try { return new DriveFiles(await globalThis.showDirectoryPicker({ id, mode: "readwrite" }), top); }
  catch (e) { if (e && e.name === "AbortError") return null; throw new CardError(CF_E.IO, `The drive: ${e.message || e}`); }
}

// the first FM-1 among midi's ports that answers a card request (a stat of "/"): a CardFiles, or null. want(name) picks
// ports by name (all by default)
export async function findCard(midi, want = () => true, timeout = 600) {
  const ps = pairs(midi).filter((p) => !IS_BLUETOOTH(p.name) && want(p.name));
  for (const p of [...ps.filter((p) => usualName(p.name)), ...ps.filter((p) => !usualName(p.name))]) {   // (FM-1's names first)
    try { await p.input.open(); await p.output.open(); } catch (_) { continue; }
    const c = new CardFiles(new PortLink(p.input, p.output), timeout);
    try {
      const a = await c.ask(CF.STAT, z("/"), timeout);   // (the root: no CRC to read, so no long stat wait)
      if (a[0] > CF_E.EXISTS) throw new Error("not a card's answer");   // (any status of the card's: the FM-1, a card in or not)
      c.timeout = 3000;
      return c;
    } catch (e) { c.close(); }
  }
  return null;
}
