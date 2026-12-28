// renders offline through the modules that are linked into qjsm, run by qjsm-sound.sh
const stk = await import('stk');
const so = await import('sndobj');
const lab = await import('labsound');

function check(name, peak) {
  if(!(peak > 0.5)) throw new Error(`${name}: peak ${peak.toFixed(3)}`);
}

const peak = samples => samples.reduce((max, v) => Math.max(max, Math.abs(v)), 0);

const sine = new stk.SineWave();
sine.frequency = 440;
check('stk', peak(Array.from({ length: 512 }, () => sine.tick())));

const osc = new so.Oscili(new so.HarmTable(), 440, 1);
const out = [];

for(let i = 0; i < 4; i++) {
  osc.process();
  for(let j = 0; j < 128; j++) out.push(osc.output(j));
}

check('sndobj', peak(out));

const ctx = new lab.OfflineAudioContext(1, 4096, 44100);
const node = new lab.OscillatorNode(ctx);
node.connect(ctx.destination);
node.start();
check('labsound', peak((await ctx.startRendering()).getChannelData(0)));
console.log('PASS: stk sndobj labsound');
