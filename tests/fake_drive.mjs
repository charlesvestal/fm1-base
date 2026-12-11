// SPDX-License-Identifier: MPL-2.0
// A drive's folder in memory with the File System Access API's calls web/fm1files.js's DriveFiles uses
// (getDirectoryHandle, getFileHandle, entries, removeEntry; getFile, createWritable): for the tests of pages that write
// to a drive. new FakeDir("NAME"); .tree() lists every file's path and size
export class FakeFile {
  constructor(name, data = new Uint8Array(0)) { this.kind = "file"; this.name = name; this.data = data; this.mtime = Date.UTC(2026, 11, 11, 12); }
  async getFile() {
    const d = this.data, t = this.mtime;
    return { size: d.length, lastModified: t, arrayBuffer: async () => d.slice().buffer };
  }
  async createWritable() {
    const parts = [];
    return {
      write: async (x) => { parts.push(new Uint8Array(x.buffer ? x.buffer.slice(x.byteOffset, x.byteOffset + x.byteLength) : x)); },
      close: async () => {
        const n = parts.reduce((a, p) => a + p.length, 0), out = new Uint8Array(n);
        let at = 0;
        for (const p of parts) { out.set(p, at); at += p.length; }
        this.data = out;
      },
    };
  }
}
const notFound = () => Object.assign(new Error("not found"), { name: "NotFoundError" });
const mismatch = () => Object.assign(new Error("wrong kind"), { name: "TypeMismatchError" });
export class FakeDir {
  constructor(name) { this.kind = "directory"; this.name = name; this.kids = new Map(); }
  async getDirectoryHandle(n, o = {}) {
    let h = this.kids.get(n);
    if (!h) { if (!o.create) throw notFound(); h = new FakeDir(n); this.kids.set(n, h); }
    if (h.kind !== "directory") throw mismatch();
    return h;
  }
  async getFileHandle(n, o = {}) {
    let h = this.kids.get(n);
    if (!h) { if (!o.create) throw notFound(); h = new FakeFile(n); this.kids.set(n, h); }
    if (h.kind !== "file") throw mismatch();
    return h;
  }
  async removeEntry(n) { if (!this.kids.delete(n)) throw notFound(); }
  async *entries() { for (const e of this.kids) yield e; }
  tree(at = "") {
    const out = [];
    for (const [n, h] of this.kids) h.kind === "directory" ? out.push(...h.tree(at + n + "/")) : out.push(`${at}${n} ${h.data.length}`);
    return out.sort();
  }
}
