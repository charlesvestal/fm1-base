// SPDX-License-Identifier: MPL-2.0
// web/fm1files.js's DriveFiles (a drive on this computer, CardFiles' calls) on a drive in memory (tests/fake_drive.mjs):
// folders made, files written, read, listed, stat'd with and without a CRC, renamed, deleted; sync writes only what is
// missing or different; a drive whose samples folder itself was picked; chooseDrive cancelled, and in a browser without
// the API
import { DriveFiles, CardError, chooseDrive, cfCrc32 } from "../web/fm1files.js";
import { FakeDir } from "./fake_drive.mjs";

let bad = 0;
const check = (what, ok, got) => { console.log((ok ? "  ok   " : "  FAIL ") + what + (ok || got === undefined ? "" : ` (${JSON.stringify(got)})`)); bad += !ok; };
const bytes = (n, k) => Uint8Array.from({ length: n }, (_, i) => (i * k + 1) & 0xFF);

const root = new FakeDir("CARD"), d = new DriveFiles(root);
await d.mkdir("/FM1/FM-1_16/FACTORY");
const a = bytes(5000, 7), b = bytes(300, 3);
await d.write("/FM1/FM-1_16/FACTORY/a.wav", a);
check("a file written, its folders made", JSON.stringify(root.tree()) === JSON.stringify(["FM1/FM-1_16/FACTORY/a.wav 5000"]), root.tree());
const r = await d.read("/FM1/FM-1_16/FACTORY/a.wav");
check("read back the same", r.length === a.length && r.every((x, i) => x === a[i]));
const st = await d.stat("/FM1/FM-1_16/FACTORY/a.wav", true), st0 = await d.stat("/FM1/FM-1_16/FACTORY/a.wav");
check("stat: size, the CRC when asked, a FAT date", st.size === 5000 && !st.folder && st.crc === cfCrc32(a) && st0.crc === undefined &&
  st.date >>> 25 === 46 && (st.date >>> 21 & 15) === 12, st);
check("stat: a folder, the top, missing ones", (await d.stat("/FM1")).folder && (await d.stat("/")).folder &&
  (await d.stat("/nope.wav")) === null && (await d.stat("/nope/x.wav")) === null);
const ls = await d.ls("/FM1/FM-1_16/FACTORY");
check("ls", ls.length === 1 && ls[0].name === "a.wav" && ls[0].size === 5000 && !ls[0].folder, ls);
let err = null;
try { await d.read("/FM1/none.wav"); } catch (e) { err = e; }
check("a missing file: CardError 2", err instanceof CardError && err.status === 2, err && err.message);
err = null;
try { await d.ls("/none"); } catch (e) { err = e; }
check("a missing folder: CardError 2", err instanceof CardError && err.status === 2, err && err.message);
await d.rename("/FM1/FM-1_16/FACTORY/a.wav", "/FM1/FM-1_16/FACTORY/c.wav");
check("renamed", JSON.stringify(root.tree()) === JSON.stringify(["FM1/FM-1_16/FACTORY/c.wav 5000"]), root.tree());
await d.delete("/FM1/FM-1_16/FACTORY/c.wav");
check("deleted", root.tree().length === 0, root.tree());

// sync: what is missing or different, nothing else
const f = root.kids.get("FM1").kids.get("FM-1_16").kids.get("FACTORY");
let done = await d.sync([{ name: "a.wav", data: a }, { name: "b.wav", data: b }], "/FM1/FM-1_16/FACTORY");
check("sync on an empty folder: both written", done.join() === "a.wav,b.wav", done);
const keep = f.kids.get("a.wav");
done = await d.sync([{ name: "a.wav", data: a }, { name: "b.wav", data: bytes(300, 5) }], "/FM1/FM-1_16/FACTORY");
check("sync again: only the changed one (same size, other bytes)", done.join() === "b.wav" && f.kids.get("a.wav") === keep && f.kids.get("b.wav").data[1] === 6, done);

// the samples folder itself picked: "/samples/..." paths land in it
const sm = new FakeDir("samples"), ds = new DriveFiles(sm, "samples");
await ds.write("/samples/kit/x.wav", b);
check("the samples folder picked: /samples/kit/x.wav in it", JSON.stringify(sm.tree()) === JSON.stringify(["kit/x.wav 300"]), sm.tree());

// chooseDrive: the picker cancelled, a picked drive, no API
globalThis.showDirectoryPicker = async () => { throw Object.assign(new Error("cancel"), { name: "AbortError" }); };
check("chooseDrive: cancelled is null", (await chooseDrive()) === null);
globalThis.showDirectoryPicker = async (o) => (check("chooseDrive asks to write", o.mode === "readwrite"), root);
const c = await chooseDrive();
check("chooseDrive: a DriveFiles on the folder picked", c instanceof DriveFiles && c.root === root);
delete globalThis.showDirectoryPicker;
err = null;
try { await chooseDrive(); } catch (e) { err = e; }
check("chooseDrive without the API: it says to use Chrome or Edge", err instanceof CardError && /Chrome or Edge/.test(err.message), err && err.message);

console.log(bad ? "DRIVE FILES FAILED" : "drive files: ok");
process.exit(bad ? 1 : 0);
