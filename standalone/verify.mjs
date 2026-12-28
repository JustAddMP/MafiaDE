// Run after build.cmd with sibling server and sdk checkouts.
import { spawn, spawnSync } from 'node:child_process'
import { createInterface } from 'node:readline'
import { once } from 'node:events'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'

import { createSocket } from 'node:dgram'
import { mkdtempSync, writeFileSync, readFileSync, unlinkSync, rmdirSync } from 'node:fs'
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
const paths = 'car 8 taxi 0 10 0 2000 10 0 2000 50 0\nped 2 - 0 20 0 2000 20 0 2000 60 0\n'
writeFileSync(routes, paths)
const database = join(temp, 'probe.sqlite')
const state = join(temp, 'world.state')
const movingClock = '17 1 _default_game_rainy'

function environment(persist) {
  // Windows treats environment names case-insensitively. Do not read or
  // overwrite a real server's checkpoint when invoking this probe.
  const fixtures = new Set(['JUSTADDMP_STATE', 'JUSTADDMP_ROUTES', 'JUSTADDMP_ACCOUNTS', 'JUSTADDMP_WORLD'])
  const env = Object.fromEntries(Object.entries(process.env).filter(([key]) => !fixtures.has(key.toUpperCase())))
  Object.assign(env, { JUSTADDMP_ACCOUNTS: accounts, JUSTADDMP_WORLD: climate })
  if (persist) Object.assign(env, { JUSTADDMP_ROUTES: routes, JUSTADDMP_STATE: state })
  return env
}

function mustReject() {
  const result = spawnSync(directory + '/MafiaServer.exe', ['--port', '0'], {
    cwd, env: environment(true), windowsHide: true, encoding: 'utf8', input: 'stop\n', timeout: 5000
  })
  assert.ifError(result.error)
  assert.ok(result.status > 0, 'unexpectedly accepted conflicting or invalid state')
  assert.equal(result.stdout.trim(), '', 'announced readiness before validating state')
  assert.match(result.stderr, /JUSTADDMP_STATE/)
}

function savedHour() {
  const lines = readFileSync(state, 'utf8').split('\n')
  assert.match(lines[0], /^JAMP-WORLD 1 /)
  const hour = Number(lines[1])
  assert.ok(hour > 17 && hour < 18, 'shutdown must save the advanced clock')
  return hour
}

// Exercise payload validation independently of accidental corruption.
function withBody(checkpoint, change) {
  const split = checkpoint.indexOf(10)
  const prefix = checkpoint.subarray(0, split).toString().replace(/[0-9]+$/, '')
  const body = Buffer.from(change(checkpoint.subarray(split + 1).toString()))
  let sum = 14695981039346656037n
  for (const byte of body) sum = BigInt.asUintN(64, (sum ^ BigInt(byte)) * 1099511628211n)
  return Buffer.concat([Buffer.from(prefix + sum + '\n'), body])
}

function checkRejections() {
  const checkpoint = readFileSync(state)
  // Valid but different inputs must not silently apply old state or start over.
  for (const [file, content, changed] of [
    [routes, paths, paths.replace('car 8', 'car 9')],
    [climate, movingClock, movingClock.replace('17 1', '18 1')]
  ]) {
    writeFileSync(file, changed)
    mustReject()
    assert.deepEqual(readFileSync(state), checkpoint)
    writeFileSync(file, content)
  }
  for (const bad of [
    Buffer.alloc(0), checkpoint.subarray(0, -5), Buffer.alloc(65537),
    withBody(checkpoint, body => body.replace(/^[^\n]+/, '24')),
    withBody(checkpoint, body => body + '\ntrailing data'),
    withBody(checkpoint, body => body.slice(0, body.indexOf('\n') + 1))
  ]) {
    writeFileSync(state, bad)
    mustReject()
    assert.deepEqual(readFileSync(state), bad)
  }
  writeFileSync(state, checkpoint)
}

async function run(pass, priorHour) {
  const env = environment(pass >= 3)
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
    if (pass === 3) mustReject() // a second writer must fail while the first is running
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
    const args = [String(port), String(pass)]
    if (pass === 4) args.push(String(priorHour))
    const probe = spawn(directory + '/probe.exe', args, {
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
async function scenario(mode) {
  const env = environment(false)
  if (mode === 'junction') delete env.JUSTADDMP_ACCOUNTS
  env.JUSTADDMP_ROUTES = routes
  if (mode !== 'junction') {
    env.JUSTADDMP_AMMO = "2"
    env.JUSTADDMP_STATE = state
    writeFileSync(routes, [
      'car 1 taxi 0 0 0 200 0 0 200 40 0',
      'ped 1 - 0 8 0 200 8 0 200 60 0',
      'car 2 taxi 0 16 0 200 16 0 200 80 0',
      'object barrel_1 6 4 0'
    ].join('\n'))
  } else writeFileSync(routes, [
    'police 9 patrol 0 10 0 8 10 0 80 10 0 80 40 0',
    'road 8 10 0 8 -45 0 -25 -45 0',
    'ped 2 - 0 -16 0 5 -16 0 12 -16 0 12 -80 0',
    'walk 5 -16 0 5 -50 0 -20 -50 0',
    'car 8 taxi -10 50 0 150 50 0 150 90 0',
    'car 8 taxi 0 40 0 0 180 0 -50 180 0',
    'ped 1 - 400 400 0 600 400 0 600 600 0',
    'backup 6 backup_car 28 -20 0 34 -20 0 95 -20 0 95 -60 0',
    'roadblock 34 -20 0'
  ].join('\n'))
  const host = spawn(directory + '/MafiaServer.exe', ['--port','0'], {
    cwd, env, windowsHide:true, stdio:['pipe','pipe','inherit'], timeout:25000
  })
  const closed = once(host,'close')
  const output = createInterface({ input: host.stdout })
  try {
    const [line] = await Promise.race([once(output,'line'),closed.then(()=>[null])])
    const {port} = JSON.parse(line)
    const client = spawn(directory + '/probe.exe',[String(port),mode], {
      cwd, windowsHide:true, stdio:'inherit', timeout:18000
    })
    assert.equal((await once(client,'close'))[0],0)
  } finally {
    if (host.stdin.writable) host.stdin.end('stop\n')
    assert.equal((await closed)[0],0)
  }
}
try {
  await run(1)
  await run(2)
  writeFileSync(climate, movingClock)
  await run(3)
  const hour = savedHour()
  checkRejections()
  await run(4, hour)
  assert.ok(savedHour() > hour, 'the clock must continue across restarts')
  await scenario('junction')
  unlinkSync(state)
  await scenario('edit')
  await scenario('restore')
  console.log('PASS native clock and route restart, exclusive writer and invalid checkpoint handling')
} finally {
  for (const file of [accounts, climate, routes, state, state + '.lock', database, database + '-wal', database + '-shm']) {
    try { unlinkSync(file) } catch (error) { if (error.code !== 'ENOENT') throw error }
  }
  rmdirSync(temp)
}
