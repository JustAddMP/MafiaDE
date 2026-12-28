export default function probe(server) {
  server.on('playerConnect', player => {
    if (player.name !== 'Driver') return
    player.sendMessage('Welcome Driver')
    player.extension('equipWeapon', 'rev_alf_a_v1')
    player.setHealth(90)
    player.extension('setOutfit', 'tommy_suit')
  })
}
