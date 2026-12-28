export default function probe(server) {
  server.command('check', player => {
    const profile = server.profile(player.id)
    if (!profile.persistent) throw new Error('Expected a persistent account')
    profile.give('rev_alf_a_v1', 1)
    server.world.set('joins', (server.world.get('joins') ?? 0) + 1)
    player.sendMessage('Welcome Driver ' + profile.inventory.rev_alf_a_v1 + ' ' + server.world.get('joins'))
    player.extension('equipWeapon', 'rev_alf_a_v1')
    player.setHealth(90)
    player.extension('setOutfit', 'tommy_suit')
  }, 'admin')
}
