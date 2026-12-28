"""Run from the repo root with python -B tests/test_sync_review.py. Lua tests require lupa."""
from collections import defaultdict
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import sys
from types import SimpleNamespace
import unittest

root = Path(__file__).resolve().parents[1]
sync = SimpleNamespace(**{k: v for k, v in runpy.run_path(str(root / "tools/sync_compare.py")).items()
                          if not k.startswith("__")})
sys.path.insert(0, str(root / "out/test-python"))


class Coverage(unittest.TestCase):
    def setUp(self):
        sync.METRICS.clear()
        sync.RIDES.clear()
        self.traces = [SimpleNamespace(role=r, records=defaultdict(list)) for r in ("host", "guest")]

    def ride(self, times, change=999, missing=False):
        rows = [(t, dict(veh="A", seat="1", seated="1", sown="ours",
                         bike="0", hid="0", wrong="0", perch="0", ejects=None if missing else str(int(t >= change)))) for t in times]
        with redirect_stdout(StringIO()):
            sync.seat_flips(rows, "host on guest")
        return sync.RIDES["host on guest"]

    def test_empty_or_single_direction(self):
        self.assertTrue(sync.coverage("drive", "default", self.traces))
        self.ride(range(12))
        self.assertIn("guest on host seat.flips_per_min", sync.coverage("drive", "default", self.traces))

    def test_recorded_late_seating(self):
        recording = (root / "tests/seat-recording.trace").read_text().splitlines()
        rows = [(float(r.split()[0]), sync.parse_fields(r.split(" PR ")[1])) for r in recording]
        with redirect_stdout(StringIO()):
            sync.seat_flips(rows, "guest view")
        counts = sync.RIDES["guest view"]
        self.assertEqual(counts["ejections"], 4)
        self.assertGreater(counts["hidden_seated"], 3)

    def test_short(self):
        self.assertEqual(self.ride(range(4), 2)["early_failure"], 1)
        self.assertFalse(sync.METRICS)

    def test_clean(self):
        self.assertEqual(self.ride(range(9))["steady"], 4)
        self.assertEqual(sync.METRICS[0][1], 0)

    def test_ejection(self):
        self.ride(range(9), 4)
        self.assertEqual(sync.METRICS[0][1], 15)

    def test_interrupted(self):
        self.assertEqual(self.ride([0, 1, 2, 40, 41, 42])["steady"], 0)
        self.assertFalse(sync.METRICS)

    def test_trace_gaps_do_not_create_entries(self):
        self.ride([0, 1, 8, 9, 20, 21])
        self.assertEqual(sync.RIDES["host on guest"]["front_confirmed"], 1)
        self.assertEqual(sync.RIDES["host on guest"]["longest_car"], 1)

    def test_hold_requires_contiguous_visible_attachment(self):
        rows = [(t, dict(veh="A", seat="0", seated="1", sown="ours", ejects="0",
                         bike="0", hid=str(int(t == 60)), wrong="0", perch="0")) for t in range(121)]
        with redirect_stdout(StringIO()):
            sync.seat_flips(rows, "host on guest")
        self.assertEqual(sync.RIDES["host on guest"]["longest_car"], 59)
        self.assertEqual(sync.RIDES["host on guest"]["driver_hold"], 59)

    def test_rejoin_needs_driver(self):
        self.ride(range(12))
        sync.record("join.complete_s", 2)
        self.assertIn("host seat after rejoin", sync.coverage("seated-rejoin", "default", self.traces))

    def test_missing(self):
        self.assertEqual(self.ride(range(10), missing=True)["missing"], 10)
        self.assertFalse(sync.METRICS)

    def test_world_reload_visibility(self):
        bins = list(range(12))
        tr = SimpleNamespace(records={}, logs=[])
        self.assertEqual(sync.loaded_bins(tr, bins), bins)
        tr.logs = [(1, "local player in world"), (3, "map marker 25 removed (our world goes)"),
                   (4, "local player in world")]
        self.assertEqual(sync.loaded_bins(tr, bins), [2, 3, 4, 5, 8, 9, 10, 11])
        tr.records = {"WLD": [(0, {"active": "0"}), (1, {"active": "1"}),
                              (2, {"active": "0"}), (4, {"active": "1"})]}
        self.assertEqual(sync.loaded_bins(tr, bins), [2, 3, 8, 9, 10, 11])
        tr.records = {"WLD": [(0, {"active": "0"})]}
        self.assertEqual(sync.loaded_bins(tr, bins), [])
        tr.logs = [(3, "map marker 25 removed (our world goes)")]
        tr.records = {}
        self.assertEqual(sync.loaded_bins(tr, bins), bins[:6])
        tr.logs = [(0, "local player in world"), (2, "doors: new world (-): forgetting 0 doors"),
                   (4, "local player in world")]
        self.assertEqual(sync.loaded_bins(tr, bins), bins[:4] + bins[8:])

    def measure_drive(self, rows, who="host on guest"):
        output = StringIO()
        with redirect_stdout(output):
            sync.record_drive_speed(rows, who)
        return output.getvalue()

    def drive_rows(self, count=41, interval=0.05, **updates):
        fields = dict(have="1", key="car", pin="0", fix="0", tv="3,4,2", cv="4,3,20", tsp="5.385", csp="20.62")
        fields.update(updates)
        return [(i * interval, fields) for i in range(count)]

    def test_speed_ratio_rejects_vertical_motion_and_pins(self):
        # A pinned drop qualified at 2.031 m/s in 3D even though it moved only 0.218 m/s horizontally.
        fall = dict(tv="0.019,0.217,-2.019", cv="0.633,1.385,-0.119", tsp="2.031", csp="1.527")
        for fields in (fall, dict(fall, pin="1"), dict(pin="1"), dict(have="0"), dict(tv="2,0,99"),
                       dict(fix="2", pin="0"), dict(fix="3"), dict(fix=None),
                       dict(cv="0"), dict(tv="nan,2,1"), dict(cv="1,inf,1"), dict(key="-")):
            with self.subTest(fields=fields):
                self.assertIn("INCOMPLETE", self.measure_drive(self.drive_rows(**fields)))
                self.assertFalse(sync.METRICS)

    def test_drive_needs_count_and_span_in_one_continuous_run(self):
        rows = self.drive_rows()
        for bad in (rows[:1], self.drive_rows(29, .1), self.drive_rows(80, .01),
                    rows[:20] + [(t + 10, f) for t, f in rows[20:]],
                    rows[:20] + [(t, dict(f, key="other")) for t, f in rows[20:]],
                    rows[:20] + [(1, dict(rows[20][1], pin="1"))] + rows[21:]):
            self.assertIn("INCOMPLETE", self.measure_drive(bad))
            self.assertFalse(sync.METRICS)
        self.measure_drive(self.drive_rows(30, .1))
        self.assertEqual(sync.METRICS, [("car.speed_ratio", 1.0, "host on guest")])

    def test_ground_speed_does_not_excuse_stalled_or_slow_copies(self):
        for cv, ratio in (("0,0,12", 0), ("3.75,0,0", .75), ("8,0,0", 1.6)):
            sync.METRICS.clear()
            self.measure_drive(self.drive_rows(cv=cv))
            self.assertEqual(sync.METRICS, [("car.speed_ratio", ratio, "host on guest")])
            with redirect_stdout(StringIO()):
                self.assertEqual(sync.check(), 1)

    def test_pipeline(self):
        tx = {23: (10, {"wait": "2"})}
        f = dict(sT="23", age="12", queue="3", script="4")
        self.assertEqual(sync.pipeline_ms(tx, f), (18, 7))
        for key, value in (("sT", "0"), ("age", "-1"), ("script", "nan")):
            self.assertIsNone(sync.pipeline_ms(tx, {**f, key: value}))
        self.assertIsNone(sync.pipeline_ms({}, f))

    def test_loss_is_percent(self):
        for tr in self.traces:
            tr.records["SES"].append((0, dict(part="netsim", on="1", udp="1", latency="40",
                                              jitter="15", loss="0.02", dup="0")))
        self.assertIn("host missing stress profile", sync.coverage("drive", "stress", self.traces))
        self.assertNotIn("host missing archive profile", sync.coverage("drive", "archive", self.traces))
        for tr in self.traces:
            tr.records["SES"][0][1]["loss"] = "2.00"
        self.assertNotIn("host missing stress profile", sync.coverage("drive", "stress", self.traces))

    def test_profiles(self):
        sync.record("lat.player.p95", 80, "on guest")
        with redirect_stdout(StringIO()):
            self.assertEqual(sync.check("stress"), 0)
            self.assertEqual(sync.check(), 1)
        self.assertIn("host missing stress profile", sync.coverage("foot", "stress", self.traces))


    def test_full_release(self):
        for tr in self.traces:
            sync.record("lat.player.p95", 22, "on " + tr.role)
        for metric in ("traffic.true_p95", "traffic.shown", "npc.p95", "ped.coverage", "session.mismatch"):
            sync.record(metric, 0)
        for who in ("host on guest", "guest on host"):
            for metric in ("foot.p95", "foot.shown", "car.p95"):
                sync.record(metric, 1, who)
            rows = []
            for n in range(40):
                for t in range(121 if n in (0, 20) else 6):
                    rows.append((n * 130 + t, dict(veh=str(n), seat="1" if n < 20 else "0",
                                sown="ours", bike=str(int(n >= 20)), hid="0", wrong="0", perch="0",
                                seated="1", ejects="0")))
            with redirect_stdout(StringIO()):
                sync.seat_flips(rows, who)
        self.measure_drive(self.drive_rows(), "guest on host")
        self.measure_drive(self.drive_rows(count=1))
        for scenario in ("drive", "release"):
            self.assertEqual(sync.coverage(scenario, "default", self.traces), ["host on guest car.speed_ratio"])
        self.measure_drive(self.drive_rows())
        self.assertFalse(sync.coverage("drive", "default", self.traces))
        self.assertFalse(sync.coverage("release", "default", self.traces))
        sync.RIDES["guest on host"]["bike_confirmed"] -= 1
        self.assertTrue(sync.coverage("release", "default", self.traces))

    def test_perch_is_not_a_seat(self):
        with redirect_stdout(StringIO()):
            sync.seat_flips([(t, dict(veh="B", seat="0", bike="1", seated="1", ejects="0",
                             perch="1", hid="0", wrong="0")) for t in range(9)], "test",
                            [{"ev": "perch"}, {"ev": "off"}])
        counts = sync.RIDES["test"]
        self.assertEqual((counts["perch"], counts["bike_confirmed"], counts["unconfirmed"]), (8, 0, 1))
        self.assertEqual((counts["off_events"], counts["perch_events"]), (1, 1))
        self.assertTrue(any(m[0] == "seat.bike_fallbacks" and m[1] == 1 for m in sync.METRICS))

    def test_wrong_car_and_hidden_time(self):
        with redirect_stdout(StringIO()):
            sync.seat_flips([(t, dict(veh="A", seat="1", bike="0", seated="0", ejects="0",
                             perch="0", hid="1", wrong="1")) for t in range(6)], "test")
        counts = sync.RIDES["test"]
        self.assertEqual((counts["wrong"], counts["hid"], counts["stale"]), (5, 5, 1))


class CopyPlacement(unittest.TestCase):
    def test_transient_blocker_is_rechecked(self):
        from lupa.lua51 import LuaRuntime
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        chunk = source[source.index("function M.AsideSpotFor"):source.index("function M.PlaceLog")]
        LuaRuntime().execute("""
        local checks = 0
        M = {now=10, CarHeading=function() return 1,0 end}
        function log() end
        function mc_asidespot(x,y,hx,hy,near,mask)
          if mask == 0 then return 9,6,6 end
        end
        function M.SpotUsable()
          checks = checks + 1
          return checks > 1, 3
        end
        """ + chunk + """
        local c = {tx=0,ty=0,key="bike"}
        assert(not M.AsideSpotFor(c))
        M.now = 11
        assert(not M.AsideSpotFor(c) and checks == 1)
        M.now = 12
        assert(M.AsideSpotFor(c).i == 9 and checks == 2)
        """)


class WorldReload(unittest.TestCase):
    def test_invalid_puppet_and_immediate_world_changes(self):
        from lupa.lua51 import LuaRuntime
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        chunk = source[source.index("function M.WorldState()"):source.index("  local enter, aimInput, active, host")]
        LuaRuntime().execute("""
        local player = nil
        function valid(so) return so and so.ok end
        function log() end
        game={game={GetLoadedSaveId=function() return "test" end}}
        M={now=0, Player=function() return player end, CarsNewWorld=function() end,
           ScriptForget=function(pp) pp.forgot=true end, ResetSeat=function(pp) pp.seated=false end}
        local stale={st="alive",so={},seated=true,perch={},tx=123}
        local live={st="alive",so={ok=true},tx=321}
        M.pup={stale,live}
        """ + chunk + """
          M.WorldState()
        end
        M.Update(0.01,"")
        assert(M.events[1]=="WS 0 test")
        player={}
        M.Update(0.01,"")
        assert(M.events[1]=="WS 1 test")
        assert(stale.st=="queued" and stale.forgot and not stale.tx and not stale.perch and not stale.seated)
        assert(live.st=="alive" and live.tx==321)
        M.Update(0.01,"")
        assert(#M.events==0)
        player=nil
        M.Update(0.01,"")
        assert(M.events[1]=="WS 0 test")
        """)


class ImpactTiming(unittest.TestCase):
    def test_displayed_pose(self):
        from lupa.lua51 import LuaRuntime
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        body = source[source.index("local function pvpHittable"):source.index("-- The puppet our swing reaches")]
        LuaRuntime().execute("""
        M = {now=0}
        function valid(v) return v ~= nil end
        """ + body + """
        local x = 0
        local function pos() return {x=x,y=0,z=0} end
        local pp = {so={GetPos=pos}, st="alive"}
        M.RememberBody(pp)
        x, M.now = 0.1, 0.02
        assert(math.abs(M.BodyAt(pp,0.01).x - 0.05) < 1e-6)
        assert(M.BodyAt(pp,-1).x == x)
        pp.veh = true
        assert(M.BodyAt(pp,0.01).x == x)
        pp.veh, x = nil, 10
        assert(M.BodyAt(pp,0.01).x == x)
        x, M.now = 0.1, 0.05
        assert(M.BodyAt(pp,0.01).x == x)
        pp.so = {GetPos=pos}
        assert(M.BodyAt(pp,0.04).x == x)
        pp.hidden = true
        M.RememberBody(pp)
        assert(not pp.previousBody)
        """)


class ProviderHandover(unittest.TestCase):
    def test_release_old_ambient_entities_on_new_lease(self):
        from lupa.lua51 import LuaRuntime
        lua = LuaRuntime()
        lua.execute("""
        MafiaCoop = {now=7, inWorldAt=2, worldRevision="10", Player=function() return {} end}
        game = {game={GetLoadedSaveId=function() return "freeroam_test" end}}
        """)
        for name in ("traffic_sync", "ped_sync", "npc_sync"):
            lua.execute((root / f"src/game/{name}.lua").read_text(encoding="utf8"))
        lua.execute("""
        local M = MafiaCoop
        local T, P, N = M.Traffic, M.Peds, M.Npc
        local function step()
          local events = T.Update(0.016, "S 0 0 7")
          P.Update(0.016, "S 0 0 7")
          N.Update(0.016, "S 0 0")
          return events
        end
        step()
        local cars, peds, npcs = 0, 0, 0
        T.copies[5] = {key=5}
        T.list[7] = {}
        T.Remove = function() cars = cars+1 end
        P.copies[42] = {}
        P.queue = {42}
        local release = P.DropAll
        P.DropAll = function(why,gone)
          assert(not gone)
          peds = peds+1
          return release(why,gone)
        end
        N.copies[5] = {}
        N.host[5], N.sent[5] = {}, {}
        N.DropAllCopies = function() npcs=npcs+1; N.copies={} end
        M.worldRevision = "11"
        local events = step()
        assert(not events:find("TG 5"))  -- id 5 can already refer to the new owner's car
        assert(not next(T.list) and not next(T.copies))
        assert(not next(P.copies) and not next(P.queue))
        assert(not next(N.copies) and not next(N.host) and not next(N.sent))
        step()
        assert(cars==1 and peds==1 and npcs==1)
        """)


class SeatAdapter(unittest.TestCase):
    def test_server_correction(self):
        from lupa.lua51 import LuaRuntime
        lua = LuaRuntime()
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        handler = source[source.index("function M.ServerCorrection("):source.index("function M.Update(dt, cmds)")]
        lua.execute("""
        M = { now=10, inWorldAt=1, friendlyFire=true }
        local DOWN_HEALTH = 12
        function V(x,y,z) return {x=x, y=y, z=z} end
        """ + handler + """
        local p = {pos=V(15,0,0),health=80}
        function p:IsDeath() return false end
        function p:GetOwner() return self.car end
        function p:GetPos() return self.pos end
        function p:SetPos(v) self.pos=v end
        function p:LockControls(lock) self.lock=lock end
        local snap = {"SC","1","100","1","2","3","15","0","0"}
        p.car = {}
        M.ServerCorrection(p,snap)
        assert(p.pos.x == 15)
        p.car=nil
        M.Mission={activationWorld=1,activationAt=9}
        M.ServerCorrection(p,snap)
        assert(p.pos.x==15)
        M.ServerCorrection(p,{"SC","2","70"})
        assert(p.health==70)
        M.now=10.5
        M.ServerCorrection(p,snap)
        assert(p.pos.x==1 and p.pos.z==3)
        M.Mission={activationWorld=0,activationAt=10.5}
        p.pos=V(15,0,0)
        M.ServerCorrection(p,snap)
        assert(p.pos.x==1)
        p.pos=V(35,0,0)
        M.ServerCorrection(p,snap)
        assert(p.pos.x==35)
        M.ServerCorrection(p,{"SC","2","60"})
        assert(p.health==60)
        M.ServerCorrection(p,{"SC","2","100"})
        assert(p.health==60)
        M.ServerCorrection(p,{"SC","2","0"})
        assert(p.health==1)
        M.down={}
        M.ServerCorrection(p,{"SC","4","100"})
        assert(p.health==100 and not M.down and p.lock==false)
        """)

    def test_authoritative_seat_denial(self):
        from lupa.lua51 import LuaRuntime
        lua = LuaRuntime()
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        handler = source[source.index("function M.SeatDenied("):source.index("function M.Update(dt, cmds)")]
        lua.execute("""
        M = {}
        function log() end
        """ + handler + """
        local p = {exits=0}
        function p:GetOffVehicle() self.exits=self.exits+1 end
        local verdict = {"SD", "0:77", "1", "2"}
        M.SeatDenied(p, verdict)
        M.my={key="0:88", seat=1}
        M.SeatDenied(p, verdict)
        M.my={key="0:77", seat=0}
        M.SeatDenied(p, verdict)
        assert(p.exits==0)
        M.my.seat=1
        M.SeatDenied(p, verdict)
        assert(p.exits==1)
        """)


    def test_actual_lua(self):
        from lupa.lua51 import LuaRuntime
        lua = LuaRuntime()
        source = (root / "src/game/player_sync.lua").read_text(encoding="utf8")
        lua.compile(source)
        adapter = source[source.index("local RESEAT_FAST"):source.index("function M.SeatDriverNow")]
        adapter = source[source.index("function M.Hide("):source.index("function M.GetOut(")] + adapter
        bike = source[source.index("function M.OnBike"):source.index("function M.VCall")]
        bike += source[source.index("function M.BikeNeedsMove"):source.index("local function setTransform")]
        bike += source[source.index("local BIKE_TRIES"):source.index("function M.PerchStart")]
        lua.execute("""
        M = {now=0, KeyOf=function() return nil end, WantsBrain=function() return false end}
        function valid(v) return v ~= nil end
        function same(a,b) return a and b and a==b end
        function guidNum(v) return 10 end
        function log() end
        function trace() end
        function try(name,f,...) return f(...) end
        local ANIM_WAIT=4
        """ + adapter + bike + """
        local so = {calls=0, exits=0}
        function so:ShowModel(show) self.visible=show end
        function so:SetPhysState() error("seat confirmation must preserve physics") end
        function so:GetOwner() return self.owner end
        function so:GetOnVehicle(car,seat,animate)
          assert(seat==2 and not animate)
          self.calls=self.calls+1
        end
        function so:GetOutCarFast(car) self.exits=self.exits+1; self.owner=nil end
        local car = {GetSeatOwner=function(self) return self.occ end}
        local pp={so=so, seat=1, vkey="A", id=1, brain=true}
        local c={ent=car}
        M.ResetSeat(pp,"A/1",car)
        M.Seat(pp,c)
        assert(so.calls==1 and not pp.seated)
        M.now=0.05
        M.Seat(pp,c)
        assert(so.calls==1)
        pp.hidden=true
        so.owner=car; car.occ=so
        M.Seat(pp,c)
        assert(pp.seated and pp.seatStatus=="confirmed" and so.visible and not pp.hidden)
        local b={GetSeatOwner=car.GetSeatOwner}
        pp.vkey="B"; c.ent=b
        M.ResetSeat(pp,"B/1",b)
        M.Seat(pp,c)
        assert(so.exits==1 and so.calls==1 and not pp.seated)
        b.occ={}
        M.Seat(pp,c)
        assert(so.calls==1 and pp.seatStatus=="blocked")
        b.occ=nil
        M.Seat(pp,c)
        assert(so.calls==2)
        M.ResetSeat(pp,nil,nil)
        assert(not pp.pendingUntil and not pp.seated and not pp.seatCar)
        M.ResetSeat(pp,"B/1",nil)
        assert(not pp.pendingUntil)
        M.ResetSeat(pp,"B/1",b)
        M.Seat(pp,c)
        assert(so.calls==3)
        so.owner=b; b.occ={}
        M.now=5
        M.Seat(pp,c)
        assert(so.calls==3 and so.exits==2 and not pp.seated)
        pp.seat=0
        local bike={ent=b,mc={GetSeatOwner=function(self) return self.holder end}}
        bike.mc.holder={}
        M.ResetSeat(pp,"B/0",b)
        assert(not M.SeatBike(pp,bike) and pp.seatStatus=="blocked")
        bike.mc.holder=so
        assert(M.SeatBike(pp,bike) and pp.seated)
        local x, rot = 0.004, -1
        function b:GetPos() return {x=x,y=0,z=0} end
        function b:GetRot() return {v={x=0,y=0,z=0},s=rot} end
        bike.tx,bike.ty,bike.tz,bike.qx,bike.qy,bike.qz,bike.qw=0,0,0,0,0,0,1
        assert(not M.BikeNeedsMove(bike))
        x=0.06
        assert(M.BikeNeedsMove(bike))
        x,rot=0,0.98
        assert(M.BikeNeedsMove(bike))
        local calls=0
        function so:GetOnVehicle(ent,seat,anim)
          assert(ent==b and seat==1 and not anim)
          calls=calls+1
        end
        function M.PerchStart(pp,c) pp.perch={t=M.now} end
        function M.PerchTick() end
        function M.PerchEnd(pp) pp.perch=nil end
        function mc_seatloop(id,t) return t and pp.ejects>=3 end
        so.owner=nil
        for n=1,3 do
          bike.mc.holder=nil
          M.now=M.now+0.08
          assert(M.SeatBike(pp,bike) and not pp.seated and pp.ejects==n)
          M.now=M.now+0.10
          assert(M.SeatBike(pp,bike) and calls==n-1)
          if n<3 then
            M.now=M.now+0.30
            assert(M.SeatBike(pp,bike) and calls==n)
            bike.mc.holder=so
            assert(M.SeatBike(pp,bike) and pp.seated)
          end
        end
        assert(pp.perch and not pp.seated)
        M.now=M.now+2.1
        assert(M.SeatBike(pp,bike) and not pp.perch and calls==3)
        bike.mc.holder=so
        assert(M.SeatBike(pp,bike) and pp.seated)
        bike.mc.holder=nil
        assert(M.SeatBike(pp,bike) and pp.perch.stay)
        M.now=M.now+15
        assert(M.SeatBike(pp,bike) and calls==3)
        M.ResetSeat(pp,nil,nil)
        assert(not pp.seated and not pp.bikeRecovery and not pp.bikeRetryAt and pp.seatStatus=="exit")
        """)


if __name__ == "__main__":
    unittest.main()
