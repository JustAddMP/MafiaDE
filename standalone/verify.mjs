// Run after build.cmd with sibling server and sdk checkouts.
import { spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { once } from 'node:events'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'

const cwd = fileURLToPath(new URL('../', import.meta.url))
const directory = process.argv[2] ?? 'out'
const host = spawn(process.execPath, [
  '../server/server.mjs', '--native', directory + '/MafiaServer.exe', '--game', 'mafia-de',
  '--port', '0', '--sdk', '../sdk/src/index.mjs', '--plugin', 'standalone/probe-plugin.mjs'
], { cwd, windowsHide: true, stdio: ['pipe', 'pipe', 'inherit'] })
const closed = once(host, 'close')
const output = createInterface({ input: host.stdout })
const timer = setTimeout(() => host.kill(), 30000)
try {
  const [ready] = await Promise.race([once(output, 'line'), closed.then(() => [null])])
  const { port } = JSON.parse(ready)
  assert.ok(port)
  const probe = spawn(directory + '/probe.exe', [String(port)], {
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
