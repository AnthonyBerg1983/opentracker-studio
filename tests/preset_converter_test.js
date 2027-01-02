const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

const root = path.resolve(__dirname, "..");
const converter = path.join(root, "docs/preset-converter");
const read = (file) => fs.readFileSync(path.join(converter, file), "utf8");

function alphaBank() {
  const data = new Uint8Array(16 * 266);
  for (let group = 0; group < 16; group++) {
    const offset = group * 266;
    data.set([0xf0, 0x41, 0x37, 0, 0x23, 0x20, 1, 0, group * 4], offset);
    data[offset + 265] = 0xf7;
  }
  return data;
}

function dxBank() {
  const data = new Uint8Array(4104);
  data.set([0xf0, 0x43, 0, 9, 0x20, 0]);
  data[116] = 7; // voice 1 algorithm: packet offset 6 + record offset 110
  data[4102] = 121;
  data[4103] = 0xf7;
  return data;
}

function schemas() {
  const context = { window: {} };
  vm.runInNewContext(read("schemas.js"), context);
  return context.window.OT_PRESET_SCHEMAS;
}

test("synced templates retain Alpha Juno and DX7 bank decoding", () => {
  const decode = schemas().decodeByTemplate;
  const alpha = decode({ stem: "alpha_juno" }, alphaBank(), "bank.syx");
  assert.equal(alpha.patches.length, 64);
  assert.equal(alpha.patches[63].program, 63);
  const dx = decode({ stem: "minidexed" }, dxBank(), "bank.syx");
  assert.equal(dx.patches.length, 32);
  assert.equal(dx.patches[0].rawBytes[134], 7);
  assert.equal(decode({ stem: "yamaha_dx7" }, dxBank(), "bank.syx").patches.length, 32);
  const corrupt = dxBank();
  corrupt[6] = 1;
  assert.match(decode({ stem: "minidexed" }, corrupt, "bank.syx").error, /checksum/i);
  assert.match(decode({ stem: "yamaha_dx7" }, new Uint8Array([0xf0, 0x7d, 0xf7]), "x.syx").error, /Expected/);
});

test("DX7 single dumps validate checksum and preserve parameter data", () => {
  const data = new Uint8Array(163);
  data.set([0xf0, 0x43, 3, 0, 1, 0x1b]);
  data[140] = 7;
  data[161] = 121;
  data[162] = 0xf7;
  const decode = schemas().decodeByTemplate;
  const result = decode({ stem: "yamaha_dx7" }, data, "voice.syx");
  assert.equal(result.patches[0].rawBytes[134], 7);
  assert.equal(result.patches[0].program, null);
  data[161] = 0;
  assert.match(decode({ stem: "yamaha_dx7" }, data, "voice.syx").error, /checksum/i);
});

test("bundled templates match the device templates", () => {
  const source = path.join(root, "Patches/MIDI");
  const files = fs.readdirSync(source).filter((file) => file.endsWith(".ccmap")).sort();
  assert.deepEqual(fs.readdirSync(path.join(converter, "templates")).sort(), files);
  for (const file of files)
    assert.equal(read(`templates/${file}`), fs.readFileSync(path.join(source, file), "utf8"), file);
});

function makeBrowser() {
  const elements = new Map();
  let downloaded;
  class Element {
    constructor() { this.handlers = {}; this.classList = { add() {}, remove() {} }; }
    addEventListener(name, fn) { this.handlers[name] = fn; }
    appendChild() {}
    click() {}
  }
  const document = {
    baseURI: "https://example.test/preset-converter/",
    getElementById(id) {
      if (!elements.has(id)) elements.set(id, new Element());
      return elements.get(id);
    },
    createElement() { return new Element(); },
  };
  class BrowserURL extends URL {}
  BrowserURL.createObjectURL = (blob) => { downloaded = blob; return "blob:test"; };
  BrowserURL.revokeObjectURL = () => {};
  const context = {
    document, window: {}, URL: BrowserURL, TextEncoder, Blob,
    fetch: async (url) => ({ ok: true, text: async () => read(`templates/${path.basename(url.pathname)}`) }),
  };
  vm.runInNewContext(read("schemas.js"), context);
  vm.runInNewContext(read("converter.js"), context);
  const settle = () => new Promise((resolve) => setImmediate(resolve));
  return { elements, settle, downloaded: () => downloaded };
}

test("browser converts DX7 parameters and rejects unmapped templates", async () => {
  const browser = makeBrowser();
  await browser.settle();
  const select = browser.elements.get("templateSelect");
  select.value = "yamaha_dx7";
  await select.handlers.change();
  const drop = browser.elements.get("dropZone");
  const data = dxBank();
  drop.handlers.drop({ preventDefault() {}, dataTransfer: { files: [{
    name: "Bank.syx", arrayBuffer: async () => data.buffer,
  }] } });
  await browser.settle();
  const button = browser.elements.get("downloadBtn");
  assert.equal(button.disabled, false);
  button.handlers.click();
  const zip = new Uint8Array(await browser.downloaded().arrayBuffer());
  const header = new DataView(zip.buffer);
  const nameLength = header.getUint16(26, true);
  const payloadLength = header.getUint32(18, true);
  const payload = new TextDecoder().decode(zip.slice(30 + nameLength, 30 + nameLength + payloadLength));
  assert.match(payload, /template=yamaha_dx7\n/);
  assert.match(payload, /\nv0=29\n/);

  select.value = "novation_nova";
  await select.handlers.change();
  drop.handlers.drop({ preventDefault() {}, dataTransfer: { files: [{
    name: "unsupported.syx", arrayBuffer: async () => data.buffer,
  }] } });
  await browser.settle();
  assert.equal(button.disabled, true);
  assert.match(browser.elements.get("status").textContent, /no supported SysEx parameter mappings/);
});
