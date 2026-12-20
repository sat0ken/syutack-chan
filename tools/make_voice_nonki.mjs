#!/usr/bin/env node
// 吹き出しのセリフを nonkiTTS (https://github.com/kabayan/nonkiTTS) で読み上げ、
// M5Unified の Speaker.playRaw() で鳴らせる 16bit PCM 配列と、口パク用の音量
// エンベロープとして Voices.h に書き出す (make_voice.py の nonkiTTS 版。出力形式は同じ)。
//
// nonkiTTS は端末の中だけで動く小型の日本語 TTS。ここでは PC の Node.js で
// nonkiTTS の WASM 版を動かして音声を作り、スタックチャンには録音済みの PCM として
// 埋め込む (本体で音声合成はしないので、パーティションの変更やライブラリの追加は要らない)。
//
// 使い方 (スケッチフォルダで実行):
//   1. git clone --depth 1 https://github.com/kabayan/nonkiTTS.git ../nonkiTTS
//   2. node tools/make_voice_nonki.mjs --nonki ../nonkiTTS
//      node tools/make_voice_nonki.mjs --nonki ../nonkiTTS --voice man3     (声を変える)
//      node tools/make_voice_nonki.mjs --nonki ../nonkiTTS --dialect kansai (関西弁の抑揚)
//      node tools/make_voice_nonki.mjs --nonki ../nonkiTTS --list           (声の一覧)
//      node tools/make_voice_nonki.mjs --nonki ../nonkiTTS --samples out/   (全部の声で試し読みした WAV を作るだけ)
// 必要: Node.js 18 以上 (追加のパッケージは要らない)
// セリフ: tools/phrases.json (make_voice.py と共通)
// 出力: Voices.h
//
// 声の重みとコードは MIT。日本語の声は Irodori-TTS で作った音声から学習されていて、
// 他人の声へのなりすましや、人を誤解させる目的での利用はしないこと (nonkiTTS の NOTICE.md)。

import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const OUT_H = path.join(HERE, '..', 'Voices.h');
const PHRASES = JSON.parse(fs.readFileSync(path.join(HERE, 'phrases.json'), 'utf8')).phrases;

const SAMPLE_RATE = 16000;  // 実機で鳴らすサンプリングレート (nonkiTTS は 22050 Hz で出すので変換する)
const FRAME_MS = 20;        // 口パク用エンベロープの1コマの長さ (loop() の周期に合わせる)
const PEAK = 0.9;           // 各セリフの最大振幅をフルスケールのこの割合にそろえる
const PRE_MS = 50;          // 前後の無音はこの長さだけ残して削る (make_voice.py の
const POST_MS = 100;        //   prePhonemeLength / postPhonemeLength と同じ)
const SAMPLE_TEXT = 'ぷはー、ビール美味しい！生おかわり！';  // --samples で読ませる文

function parseArgs(argv) {
  const args = { nonki: path.join(HERE, '..', '..', 'nonkiTTS'), voice: 'female2', dialect: 'standard', list: false, samples: null };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const next = () => {
      if (i + 1 >= argv.length) die(`${a} の値がありません`);
      return argv[++i];
    };
    if (a === '--nonki') args.nonki = next();
    else if (a === '--voice') args.voice = next();
    else if (a === '--dialect') args.dialect = next();
    else if (a === '--samples') args.samples = next();
    else if (a === '--list') args.list = true;
    else if (a === '-h' || a === '--help') {
      console.log(fs.readFileSync(fileURLToPath(import.meta.url), 'utf8').split('\n').filter((l) => l.startsWith('//')).map((l) => l.slice(3)).join('\n'));
      process.exit(0);
    } else die(`知らない引数です: ${a} (--help で使い方を表示)`);
  }
  return args;
}

function die(msg) {
  console.error(msg);
  process.exit(1);
}

// engine.js は fetch() で voices.json・辞書・重みを相対 URL で取りに行く。
// Node の fetch は file: を読めないので、file: だけローカルのファイルを返すようにする。
function allowFileFetch() {
  const realFetch = globalThis.fetch;
  globalThis.fetch = async (input) => {
    const url = new URL(String(input instanceof Request ? input.url : input));
    if (url.protocol !== 'file:') return realFetch(input);
    const file = fileURLToPath(url);
    if (!fs.existsSync(file)) return new Response(null, { status: 404 });
    const buf = fs.readFileSync(file);
    return new Response(buf, { headers: { 'content-length': String(buf.length) } });
  };
}

async function openEngine(nonkiDir) {
  const enginePath = path.join(nonkiDir, 'js', 'engine.js');
  if (!fs.existsSync(enginePath)) {
    die(`nonkiTTS が見つかりません: ${enginePath}\n` +
        '  git clone --depth 1 https://github.com/kabayan/nonkiTTS.git ../nonkiTTS\n' +
        'で取ってきて、--nonki でその場所を指定してください。');
  }
  allowFileFetch();
  const { createEngine, loadCatalog } = await import(pathToFileURL(enginePath).href);
  const catalog = await loadCatalog();
  return { engine: await createEngine(catalog), catalog };
}

function nonkiRevision(nonkiDir) {
  try {
    return execFileSync('git', ['-C', nonkiDir, 'rev-parse', '--short', 'HEAD'], { encoding: 'utf8' }).trim();
  } catch {
    return 'unknown';
  }
}

// 窓付き sinc 補間でサンプリングレートを変える (22050 Hz -> 16000 Hz)。
// 下げるときは新しいナイキスト周波数より上を落としてから間引く。
function resample(src, fromRate, toRate) {
  if (fromRate === toRate) return Float32Array.from(src);
  const ratio = toRate / fromRate;
  const cutoff = Math.min(1, ratio) * 0.95;  // 元のレート基準の正規化カットオフ
  const halfTaps = 32;
  const out = new Float32Array(Math.floor(src.length * ratio));
  for (let n = 0; n < out.length; n++) {
    const t = n / ratio;
    const center = Math.floor(t);
    let acc = 0;
    for (let k = center - halfTaps + 1; k <= center + halfTaps; k++) {
      if (k < 0 || k >= src.length) continue;
      const x = t - k;
      const sinc = x === 0 ? 1 : Math.sin(Math.PI * cutoff * x) / (Math.PI * cutoff * x);
      const w = 0.5 + 0.5 * Math.cos(Math.PI * x / halfTaps);  // Hann 窓
      acc += src[k] * cutoff * sinc * w;
    }
    out[n] = acc;
  }
  return out;
}

function normalize(pcm) {
  let peak = 0;
  for (const v of pcm) peak = Math.max(peak, Math.abs(v));
  const k = peak > 0 ? (PEAK * 32767) / peak : 0;
  return Int16Array.from(pcm, (v) => Math.max(-32768, Math.min(32767, Math.round(v * k))));
}

// nonkiTTS の出力は前後に 0.2 秒ほど無音が付くので、flash を節約するために削る。
// 切り口でプツッと鳴らないよう、両端を 5 ms でフェードさせる。
function trimSilence(pcm) {
  const th = 0.01 * 32767;
  let first = pcm.findIndex((v) => Math.abs(v) > th);
  if (first < 0) return pcm;
  let last = pcm.length - 1;
  while (last > first && Math.abs(pcm[last]) <= th) last--;
  first = Math.max(0, first - (SAMPLE_RATE * PRE_MS) / 1000);
  last = Math.min(pcm.length - 1, last + (SAMPLE_RATE * POST_MS) / 1000);
  const out = pcm.slice(first, last + 1);
  const fade = Math.min((SAMPLE_RATE * 5) / 1000, out.length >> 1);
  for (let i = 0; i < fade; i++) {
    out[i] = Math.round((out[i] * i) / fade);
    out[out.length - 1 - i] = Math.round((out[out.length - 1 - i] * i) / fade);
  }
  return out;
}

function frameRms(pcm) {
  const n = (SAMPLE_RATE * FRAME_MS) / 1000;
  const out = [];
  for (let i = 0; i < pcm.length; i += n) {
    const chunk = pcm.subarray(i, i + n);
    let sq = 0;
    for (const v of chunk) sq += v * v;
    out.push(Math.sqrt(sq / chunk.length));
  }
  return out;
}

function cArray(ctype, name, vals, perLine) {
  const lines = [];
  for (let i = 0; i < vals.length; i += perLine) lines.push('  ' + Array.from(vals.slice(i, i + perLine)).join(', ') + ',');
  return `static const ${ctype} ${name}[${vals.length}] = {\n${lines.join('\n')}\n};\n`;
}

function writeWav(file, pcm16, rate) {
  const b = Buffer.alloc(44 + pcm16.length * 2);
  b.write('RIFF', 0); b.writeUInt32LE(36 + pcm16.length * 2, 4); b.write('WAVEfmt ', 8);
  b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(1, 22); b.writeUInt32LE(rate, 24);
  b.writeUInt32LE(rate * 2, 28); b.writeUInt16LE(2, 32); b.writeUInt16LE(16, 34);
  b.write('data', 36); b.writeUInt32LE(pcm16.length * 2, 40);
  for (let i = 0; i < pcm16.length; i++) b.writeInt16LE(pcm16[i], 44 + i * 2);
  fs.writeFileSync(file, b);
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  const { engine, catalog } = await openEngine(args.nonki);
  const jaVoices = catalog.voices.filter((v) => v.lang === 'ja');

  if (args.list) {
    for (const v of jaVoices) console.log(`${v.id}: ${v.label}${v.userdictKansai ? ' (関西弁可)' : ''}`);
    return;
  }

  const synth = async (voiceId, text) => {
    const index = await engine.load(voiceId, args.dialect);
    const r = engine.run(index, text);
    return trimSilence(normalize(resample(r.pcm, r.sampleRate, SAMPLE_RATE)));
  };

  if (args.samples) {
    fs.mkdirSync(args.samples, { recursive: true });
    for (const v of jaVoices) {
      const file = path.join(args.samples, `${v.id}.wav`);
      writeWav(file, await synth(v.id, SAMPLE_TEXT), SAMPLE_RATE);
      console.log('->', file);
    }
    return;
  }

  const voice = jaVoices.find((v) => v.id === args.voice);
  if (!voice) die(`声 ${args.voice} が見つかりません (--list で一覧を確認)`);

  const clips = [];
  for (const { text, yomi } of PHRASES) {
    const pcm = await synth(voice.id, yomi);
    clips.push({ text, pcm, rms: frameRms(pcm) });
    console.log(`${text}: ${(pcm.length / SAMPLE_RATE).toFixed(2)} s`);
  }

  // 口の開き具合 0-255。全セリフ共通の最大音量を基準にし、小さな音でも
  // 口が動いて見えるよう少し持ち上げる (0.6 乗)。ごく小さい音は閉じる。
  const loudest = Math.max(...clips.map((c) => Math.max(...c.rms)));
  const mouth = (rms) => {
    const r = rms / loudest;
    return r < 0.04 ? 0 : Math.min(255, Math.round(255 * r ** 0.6));
  };

  const credit = `nonkiTTS:${voice.id}${args.dialect === 'kansai' ? ' (関西弁)' : ''}`;
  let h = '';
  h += `// 吹き出しのセリフを読み上げた ${SAMPLE_RATE} Hz / 16bit / モノラルの PCM と、口パク用の音量エンベロープ。\n`;
  h += `// tools/make_voice_nonki.mjs で生成 (直接編集しない)。音声: ${credit} (nonkiTTS ${nonkiRevision(args.nonki)}、MIT)\n\n`;
  h += '#ifndef VOICES_H_\n#define VOICES_H_\n\n#include <stdint.h>\n\n';
  h += `static const uint32_t kVoiceSampleRate = ${SAMPLE_RATE};\n`;
  h += `static const uint16_t kVoiceFrameMs = ${FRAME_MS};  // env の1コマの長さ\n\n`;
  h += 'struct VoiceClip {\n';
  h += '  const char *text;     // 吹き出しの文字列 (say() に渡す文字列と一致させる)\n';
  h += '  const int16_t *pcm;\n  uint32_t samples;\n';
  h += '  const uint8_t *env;   // 口の開き具合 0-255、kVoiceFrameMs ごと\n';
  h += '  uint16_t frames;\n};\n\n';
  clips.forEach((c, i) => {
    h += `// ${c.text}\n`;
    h += cArray('int16_t', `kVoicePcm${i}`, c.pcm, 16);
    h += cArray('uint8_t', `kVoiceEnv${i}`, c.rms.map(mouth), 25) + '\n';
  });
  h += 'static const VoiceClip kVoiceClips[] = {\n';
  clips.forEach((c, i) => {
    h += `  {"${c.text}", kVoicePcm${i}, ${c.pcm.length}, kVoiceEnv${i}, ${c.rms.length}},\n`;
  });
  h += '};\n';
  h += 'static const uint8_t kNumVoiceClips = sizeof(kVoiceClips) / sizeof(kVoiceClips[0]);\n\n';
  h += '#endif  // VOICES_H_\n';
  fs.writeFileSync(OUT_H, h);

  const bytes = clips.reduce((s, c) => s + c.pcm.length * 2, 0);
  console.log(`-> ${path.normalize(OUT_H)} (${credit}, PCM 合計 ${(bytes / 1024).toFixed(0)} KB)`);
}

main().catch((e) => die(e && e.message ? e.message : String(e)));
