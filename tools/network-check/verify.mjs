import { once } from 'node:events'
import { spawn, spawnSync } from 'node:child_process'
import { createInterface } from 'node:readline'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'
import { randomBytes } from 'node:crypto'
import { mkdtempSync, writeFileSync, unlinkSync, rmdirSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'

const peer = fileURLToPath(new URL('out/NetworkCheck.exe', import.meta.url))
const server = fileURLToPath(new URL('../../out/dedicated/MafiaServer.exe', import.meta.url))
const env = { ...process.env }
for (const setting of ['JUSTADDMP_CHECK_TOKEN', 'JUSTADDMP_ACCOUNTS', 'JUSTADDMP_WORLD', 'JUSTADDMP_STATE', 'JUSTADDMP_ROUTES', 'JUSTADDMP_AMMO']) delete env[setting]
const address = '127.0.0.1'

for (const args of [[address, '0', 'one', '2'], [address, '1', 'one', '8'], ['localhost', '0', 'one', '2']]) {
  const result = spawnSync(peer, args, { windowsHide: true, timeout: 2000, env })
  assert.equal(result.status, 1, 'Check the probe build and input validation')
}

async function round(count, impaired) {
  const registry = mkdtempSync(join(tmpdir(), 'network-check-'))
  const path = join(registry, 'test.accounts')
  const accounts = Array.from({ length: count }, (_, i) => ({
    name: 'Peer' + i, token: randomBytes(32).toString('hex')
  }))
  writeFileSync(path, accounts.map(p => p.name + ' ' + p.token).join('\n') + '\n', { mode: 0o600 })
  const host = spawn(server, ['--port', '0'], {
    windowsHide: true, timeout: 25000, env: { ...env, JUSTADDMP_ACCOUNTS: path },
    stdio: ['pipe', 'pipe', 'inherit']
  })
  const closed = new Promise(resolve => host.once('close', resolve))
  const clients = []
  try {
    await once(host, 'spawn')
    const lines = createInterface({ input: host.stdout })
    const [line] = await Promise.race([once(lines, 'line'), closed.then(() => [])])
    assert.ok(line, 'Native server exited before reporting readiness')
    const { port, game } = JSON.parse(line)
    assert.equal(game, 'mafia-de')
    assert.ok(Number.isInteger(port) && port > 0 && port <= 65535)
    const reports = await Promise.all(accounts.map(async ({ name, token }) => {
      const args = [address, String(port), name, String(count)]
      if (impaired) args.push('--impaired')
      const proc = spawn(peer, args, {
        windowsHide: true, timeout: 20000, env: { ...env, JUSTADDMP_CHECK_TOKEN: token },
        stdio: ['ignore', 'pipe', 'inherit']
      })
      clients.push(proc)
      let output = ''
      proc.stdout.setEncoding('utf8').on('data', data => { output += data })
      const [code] = await once(proc, 'close')
      assert.equal(code, 0, name + ' failed')
      return JSON.parse(output)
    }))
    const ids = reports.map(r => r.id).sort()
    assert.deepEqual(ids, accounts.map((_, i) => i + 1))
    for (const report of reports) {
      assert.deepEqual(report.peers.map(p => p.id), ids.filter(id => id !== report.id))
      for (const remote of report.peers) {
        const sender = reports.find(p => p.id === remote.id)
        assert.ok(remote.received >= 60 && remote.received <= sender.sent)
        assert.ok(remote.p50Ms >= 0 && remote.p95Ms >= remote.p50Ms)
      }
    }
    console.log(JSON.stringify({ count, impaired, reports }))
  } finally {
    for (const client of clients) if (client.exitCode === null) client.kill()
    if (host.stdin.writable) host.stdin.end('stop\n')
    const status = await closed
    unlinkSync(path)
    rmdirSync(registry)
    assert.equal(status, 0)
  }
}
await round(2, false)
await round(7, true)
