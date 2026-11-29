import * as std from 'std';

async function main() {
  const os = await import('os');

  std.puts(typeof os.setTimeout == 'function' ? 'ok\n' : 'FAIL\n');
}

main();
