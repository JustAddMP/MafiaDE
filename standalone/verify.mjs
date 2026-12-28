// Run after build.cmd with sibling server and sdk checkouts.
import { spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { once } from 'node:events'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'

import { createSocket } from 'node:dgram'
import { mkdtempSync, writeFileSync, unlinkSync, rmdirSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'

const temp = mkdtempSync(join(tmpdir(), 'jamp-probe-'))
const accounts = join(temp, 'accounts')
writeFileSync(accounts, 'Driver ' + 'a'.repeat(64) + '\nRival ' + 'b'.repeat(64) + '\n')
const cwd = fileURLToPath(new URL('../', import.meta.url))
const directory = process.argv[2] ?? 'out'
const climate = join(temp, 'world')
writeFileSync(climate, '17 0 _default_game_rainy')
const routes = join(temp, 'routes')
writeFileSync(routes, 'car 8 taxi 0 10 0 200 10 0 200 50 0\nped 2 - 0 20 0 200 20 0 200 60 0\n')
const database = join(temp, 'probe.sqlite')
async function run(pass) {
  const env = { ...process.env, JUSTADDMP_ACCOUNTS: accounts, JUSTADDMP_WORLD: climate }
  delete env.JUSTADDMP_ROUTES
  if (pass === 3) env.JUSTADDMP_ROUTES = routes
  const host = spawn(process.execPath, [
    '../server/server.mjs', '--native', directory + '/MafiaServer.exe', '--game', 'mafia-de',
    '--port', '0', '--sdk', '../sdk/src/index.mjs', '--resource', 'standalone/probe-plugin.mjs',
    '--admin', 'Driver', '--database', database
  ], { cwd, env, windowsHide: true, stdio: ['pipe', 'pipe', 'inherit'] })
  const closed = once(host, 'close')
  const output = createInterface({ input: host.stdout })
  const timer = setTimeout(() => host.kill(), 30000)
  try {
    const [ready] = await Promise.race([once(output, 'line'), closed.then(() => [null])])
    const { port } = JSON.parse(ready)
    assert.ok(port)
    const socket = createSocket('udp4')
    try {
      const reply = once(socket, 'message', { signal: AbortSignal.timeout(4000) })
      socket.send('JAMP/1?', 27962, '127.0.0.1')
      const [buffer] = await reply
      const info = JSON.parse(buffer)
      assert.equal(info.port, port)
      assert.equal(info.game, 'mafia-de')
      assert.equal(info.capacity, 7)
    } finally { socket.close() }
    const probe = spawn(directory + '/probe.exe', [String(port), String(pass)], {
      cwd, windowsHide: true, stdio: 'inherit', timeout: 22000
    })
    const [status] = await once(probe, 'close')
    assert.equal(status, 0)
  } finally {
    if (host.stdin.writable) host.stdin.end('stop\n')
    const [status] = await closed
    clearTimeout(timer)
    assert.equal(status, 0)
  }
}
try {
  await run(1)
  await run(2)
  await run(3)
} finally {
  for (const file of [accounts, climate, routes, database, database + '-wal', database + '-shm']) {
    try { unlinkSync(file) } catch (error) { if (error.code !== 'ENOENT') throw error }
  }
  rmdirSync(temp)
}
