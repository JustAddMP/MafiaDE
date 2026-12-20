function replay(trace:string) {
  const latest = new Map<string, SeatEvent>();
  const conflicts = new Set<string>();
  let samples = 0, transfers = 0, stale = 0, wrong = 0, transitions = 0;
  for (const line of trace.split(/\r?\n/)) {
    const e = parse(line);
    if (!e) continue;
    samples++;
    const last = latest.get(e.player);
    if (last && e.t < last.t) { stale++; continue; }
    const riding = (s:SeatEvent) => !["nil","-"].includes(s.key) && s.seat !== 9;
    if (last && riding(last) && riding(e) && e.key !== last.key) transfers++;
    if (!last || last.key !== e.key || last.seat !== e.seat) transitions++;
    if (e.wrong || (!riding(e) && e.seated)) wrong++;
    latest.set(e.player, e);
    if (!riding(e)) continue;
    for (const other of latest.values()) {
      if (other.player === e.player || other.key !== e.key || other.seat !== e.seat ||
          e.t - other.t > 0.25) continue;
      const pair = [e.player, other.player].sort().join("/");
      conflicts.add([e.key, e.seat, pair, e.seated && other.seated ? "both seated" : "claim"].join(" "));
    }
  }
  if (!samples) throw Error("INCOMPLETE - no PR samples");
  return {samples, transfers, transitions, stale, wrong, conflicts:[...conflicts]};
}
