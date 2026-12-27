"""One player's abilities against blocks the game's cell writer put there: points once, credit once, one swing one block."""
import time

from common import block, check, choose, lay, settle, slot_of, stand, swing

LEAFAGE, ROCK_SMASH, CUT = 1, 4, 5
BREAKABLE = 20   # a block one Rock Smash hit can break
OPEN_SPOT = (1013, 37, 1132)   # a cell of flat open ground in the test world


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)
    open_spot = OPEN_SPOT

    def clear_ahead():
        choose(p, CUT)
        cx, cy, cz = open_spot
        for _ in range(3):
            if block(run, cx, cy, cz + 1) == 0:
                return
            swing(run, p, open_spot, wait_s=4)
        assert block(run, cx, cy, cz + 1) == 0, "the cell ahead could not be cleared"

    def leafage():
        stand(run, slot, open_spot)
        clear_ahead()
        choose(p, LEAFAGE)
        first = swing(run, p, open_spot, frames=10, wait_s=5)
        again = swing(run, p, open_spot, frames=10, wait_s=5)
        assert len(first["changed"]) == 1 and first["credits"] == 1 and first["pp"][0] > first["pp"][1], f"first cast: {first}"
        assert not again["changed"] and not again["credits"] and again["pp"][0] == again["pp"][1], f"cast on a planted cell: {again}"
        assert "the use counts" in p.read_log(), "the client did not say the use counts"
        return {"cast": first, "on the planted cell": again}
    check(run, "leafage: plants once, points once, credit once", leafage)

    def cut():
        choose(p, CUT)
        first = swing(run, p, open_spot, wait_s=5)
        again = swing(run, p, open_spot, wait_s=5)
        assert len(first["changed"]) == 1 and first["credits"] == 1, f"first swing: {first}"
        assert not again["changed"] and not again["credits"], f"swing at nothing: {again}"
        return {"swing": first, "at nothing": again}
    check(run, "cut: removes the grass, credit once", cut)

    def rock():
        stand(run, slot, open_spot)
        clear_ahead()
        choose(p, ROCK_SMASH)
        lay(run, open_spot, BREAKABLE)
        swings = []
        for _ in range(8):
            got = swing(run, p, open_spot, wait_s=3)
            swings.append(got)
            if got["changed"]:
                break
        broke = [s for s in swings if s["changed"]]
        assert broke, f"no block broke in {len(swings)} swings"
        assert all(len(s["changed"]) == 1 for s in broke), f"one swing broke more than one block: {broke}"
        assert all(s["credits"] <= 1 for s in swings), f"a swing got two credits: {swings}"
        return {"swings": len(swings), "broke": broke[0]["changed"], "credits each": [s["credits"] for s in swings]}
    check(run, "rock smash: one swing breaks one block, credit once", rock)

    def walls():
        got = p.call("wall.violations")
        assert got["total"] == 0, got
        return got["total"]
    check(run, "no wall report", walls)
    return {}
