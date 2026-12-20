import { readFileSync } from "node:fs";
import { strict as assert } from "node:assert";

type SeatEvent = { t:number, player:string, key:string, seat:number, seated:boolean, wrong:boolean };
function parse(line:string):SeatEvent | undefined {
  const row = /^(\d+(?:\.\d+)?) PR (.*)$/.exec(line);
  if (!row) return;
  const f = Object.fromEntries(row[2].trim().split(/\s+/).map(x => x.split("=")));
  if (!/^\d+$/.test(f.id) || !f.veh || !/^\d+$/.test(f.seat) || !/^[01]$/.test(f.seated))
    throw Error("Malformed PR row: " + line);
  return {t:Number(row[1]), player:f.id, key:f.veh, seat:Number(f.seat),
          seated:f.seated === "1" && f.perch !== "1", wrong:f.wrong === "1"};
}
