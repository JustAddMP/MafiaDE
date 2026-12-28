export default function probe(server) {
  server.on('playerConnect', player => {
    if (player.name !== 'Driver') return
    player.sendMessage('Welcome Driver')
    player.setHealth(90)
    player.extension('setOutfit', 'tommy_suit')
  })
}
