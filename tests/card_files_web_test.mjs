// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 Charles Vestal
// web/fm1files.js against the simulator's device/files.c (examples/sd with FM1B_CARD_FILES=1, --serve) through fake
// Web MIDI ports: findCard, a file written and read back, sync (only what is missing or changed), paged listing, delete.
//   node tests/card_files_web_test.mjs SIM CARD.img
import { spawn } from "node:child_process";
import { createInterface } from "node:readline";
import { findCard } from "../web/fm1files.js";

const [sim, img] = process.argv.slice(2);
const p = spawn(sim, ["--serve"], { env: { ...process.env, FM1B_SD_IMAGE: img }, stdio: ["pipe", "pipe", "inherit"] });
const lines = createInterface({ input: p.stdout });
let busy = 0;
const held = [];
const input = { name: "SD FM-1", state: "connected", onmidimessage: null, open: async () => {} };
const output = { name: "SD FM-1", state: "connected", open: async () => {},
  send: (d) => {
    const go = () => p.stdin.write("sx " + Buffer.from(d).toString("hex").toUpperCase() + "\nrun 1\n");
    if (!busy) return go();
    held.push(go);                                 // (the FM-1 busy: what comes meanwhile waits, then is all answered)
    if (held.length === 1) setTimeout(() => { busy = 0; held.splice(0).forEach((g) => g()); }, busy);
  } };
let ready;
const started = new Promise((r) => { ready = r; });
let drop = 0, seen = 0;                            // (drop > 0: the drop-th streamed frame from here lost on the way)
lines.on("line", (l) => {
  if (l.startsWith("ok ") && ready) { const r = ready; ready = null; r(); }
  if (l.startsWith("sx ") && input.onmidimessage) {
    const d = new Uint8Array(Buffer.from(l.slice(3).trim(), "hex"));
    if (drop && d.length > 500 && ++seen === drop) { drop = 0; return; }
    input.onmidimessage({ data: d });
  }
});
p.stdin.write("run 600\n");
await started;
const midi = { inputs: new Map([["i", input]]), outputs: new Map([["o", output]]) };

let fails = 0;
const check = (ok, what) => { console.log((ok ? "  ok " : "FAIL ") + what); fails += !ok; };
const card = await findCard(midi);
check(!!card, "findCard: the simulator answers");
{                                                  // a firmware without card files: no answer, so null in about its timeout
  const quiet = { inputs: new Map([["i", { name: "FM-1", state: "connected", onmidimessage: null, open: async () => {} }]]),
    outputs: new Map([["o", { name: "FM-1", state: "connected", open: async () => {}, send: () => {} }]]) };
  const t0 = Date.now(), none = await findCard(quiet, () => true, 500), ms = Date.now() - t0;
  check(none === null && ms < 2000, `findCard: a port that never answers gives null in ${ms} ms (its timeout 500)`);
}
const data = Uint8Array.from({ length: 3000 }, (_, i) => (i * 13 + 5) & 0xFF);
await card.mkdir("/FM1/WEB");
await card.write("/FM1/WEB/one.bin", data);
const back = await card.read("/FM1/WEB/one.bin");
check(back.length === data.length && back.every((v, i) => v === data[i]), "a 3000-byte file written and read back");
{                                                  // the streamed read (0x77): whole, a sector's piece lost, a short file
  const big = Uint8Array.from({ length: 70000 }, (_, i) => (i * 31 + (i >> 9)) & 0xFF);
  await card.write("/FM1/WEB/big.bin", big);
  let parts = 0;
  const fast = await card.readFast("/FM1/WEB/big.bin", undefined, () => parts++);
  check(fast.length === big.length && fast.every((v, i) => v === big[i]) && parts === 137,
        `readFast: 70000 bytes in ${parts} sectors' frames, the same as written`);
  seen = 0; drop = 40;
  const lost = await card.readFast("/FM1/WEB/big.bin", big.length);
  check(drop === 0 && lost.every((v, i) => v === big[i]), "readFast: a frame lost on the way, asked for again from its sector");
  const small = await card.readFast("/FM1/WEB/one.bin");
  check(small.length === data.length && small.every((v, i) => v === data[i]), "readFast: a 3000-byte file (its size from the answer)");
}
const files = Array.from({ length: 16 }, (_, i) => ({ name: `a_long_file_name_${String(i).padStart(2, "0")}.wav`, data: new Uint8Array(50 + i).fill(i) }));
check((await card.sync(files, "/FM1/WEB/SET")).length === 16, "sync: 16 written");
files[5] = { name: files[5].name, data: new Uint8Array([1, 2, 3]) };
const again = await card.sync(files, "/FM1/WEB/SET");
check(again.length === 1 && again[0] === files[5].name, "sync again: only the changed one");
check((await card.ls("/FM1/WEB/SET")).length === 16, "16 entries over several pages");
{
  const wait = card.timeout, names = files.map((f) => f.name).sort();
  card.timeout = 400;
  busy = 600;
  const got = (await card.ls("/FM1/WEB/SET")).map((f) => f.name).sort();
  check(got.length === 16 && got.every((n, i) => n === names[i]), `asked for twice, answered twice: every file listed once (${got.length} of 16)`);
  busy = 600;
  await card.ls("/FM1/WEB/SET");
  const other = (await card.ls("/FM1/WEB")).map((f) => f.name);
  check(other.includes("SET") && !other.some((n) => names.includes(n)), "... another folder right after it: its own files");
  card.timeout = wait;
}
check(await card.stat("/FM1/WEB/none") === null, "stat of a missing file: null");
await card.delete("/FM1/WEB/one.bin");
check(!(await card.ls("/FM1/WEB")).some((e) => e.name === "one.bin"), "deleted");
card.close();
p.stdin.write("quit\n");
console.log("card files web: " + (fails ? `${fails} failed` : "ok"));
process.exit(fails ? 1 : 0);
