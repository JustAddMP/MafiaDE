-- Runs after PlayerSync. No host avatar exists to stand beside after Retry().
function MafiaCoop.DedicatedTick(health)
  local M = MafiaCoop
  if not M.inSession or M.isHost or not M.inWorldAt then return 0 end
  if health < 0 and not M.died then return 0 end
  local p = M.Player()
  if not p or p:IsDeath() then return 0 end
  if M.died then
    if M.now - M.inWorldAt < 3 then return 0 end
    M.died, M.diedRetry = nil, nil
  end
  if health < 0 or M.cutscene then return 0 end
  -- Match admin corrections exactly, including the low-health downed
  -- threshold and unlocking controls when the player is revived.
  M.ServerCorrection(p, { "SC", 4, health })
  M.lastHealth = p.health
  return 1
end
