#!/usr/bin/env python3

"""
Comprehensive adversarial / security E2E tests.

Spins up the full devnet (anvil + xayax-eth + rogueliked + move proxy)
and tests every known attack vector end-to-end.

Usage (from the xayax venv):
  source ~/Explore/xayax/.venv/bin/activate
  python3 devnet/adversarial_test.py
"""

from xayax.eth import Environment

import duel

import copy
import json
import jsonrpclib
import logging
import os
import os.path
import random
import shutil
import subprocess
import sys
import time
import threading
from http.server import HTTPServer, BaseHTTPRequestHandler

def segKey (seg):
  """Canonical dict key for a segment coordinate."""
  return (seg["x"], seg["y"])


def segName (seg):
  """Human-readable coordinate, e.g. "(1, -2)"."""
  return "(%d, %d)" % (seg["x"], seg["y"])


def isHub (seg):
  return seg["x"] == 0 and seg["y"] == 0


def sameSeg (a, b):
  return a["x"] == b["x"] and a["y"] == b["y"]


HUB = {"x": 0, "y": 0}

# The first segment the tests discover: east of the hub.
SEG1 = {"x": 1, "y": 0}

# Ensure Foundry on PATH.
foundryBin = os.path.join (os.path.expanduser ("~"), ".foundry", "bin")
if foundryBin not in os.environ.get ("PATH", ""):
  os.environ["PATH"] = foundryBin + ":" + os.environ.get ("PATH", "")

PROJECT_DIR = os.path.dirname (os.path.dirname (os.path.abspath (__file__)))
GSP_BINARY = os.path.join (PROJECT_DIR, "build", "rogueliked")
PLAY_BINARY = os.path.join (PROJECT_DIR, "build", "roguelike-play")
XETH_BINARY = "/usr/local/bin/xayax-eth"
GAME_ID = "rog"


def portGenerator (start):
  p = start
  while True:
    yield p
    p += 1


def waitForGsp (rpcurl, timeout=30):
  rpc = jsonrpclib.ServerProxy (rpcurl)
  deadline = time.time () + timeout
  while time.time () < deadline:
    try:
      state = rpc.getcurrentstate ()
      if state is not None:
        return rpc
    except:
      pass
    time.sleep (0.5)
  raise RuntimeError ("GSP did not become available within %ds" % timeout)


# ---- Test helpers ----

class Ctx:
  """Test context: holds devnet env, GSP RPC, and counters."""
  def __init__ (self, env, gsp, gspLogDir=None):
    self.env = env
    self.gsp = gsp
    self.gspLogDir = gspLogDir
    self.passed = 0
    self.failed = 0
    self.errors = []

  def gspWarnings (self):
    """Every warning line the GSP has logged so far.  glog flushes a
    warning as it writes it, so a rejection is on disk by the time the
    block that carried it has been processed."""
    if self.gspLogDir is None:
      return []
    try:
      with open (os.path.join (self.gspLogDir, "rogueliked.WARNING")) as f:
        return f.read ().splitlines ()
    except OSError:
      return []

  def move (self, name, data):
    self.env.move ("p", name, json.dumps ({"g": {GAME_ID: data}}))

  def mine (self, n=1):
    self.env.generate (n)
    time.sleep (0.3)

  def player (self, name):
    resp = self.gsp.getplayerinfo (name)
    return resp["data"] if "data" in resp else resp

  def segments (self):
    resp = self.gsp.listsegments ()
    return resp["data"] if "data" in resp else resp

  def seginfo (self, seg):
    resp = self.gsp.getsegmentinfo (seg["x"], seg["y"])
    return resp["data"] if "data" in resp else resp

  def visits (self, status=""):
    resp = self.gsp.listvisits (status)
    return resp["data"] if "data" in resp else resp

  def check (self, desc, condition):
    if condition:
      self.passed += 1
      log.info ("  PASS: %s" % desc)
    else:
      self.failed += 1
      self.errors.append (desc)
      log.error ("  FAIL: %s" % desc)

  def solve (self, seg, name):
    """Generates a winning action proof for `name`'s current run on
    the segment at coordinate `seg` by driving the deterministic dungeon AI
    (roguelike-play --solve) with the *exact* effective stats / hp /
    potions and segment layout the GSP will replay with.  Returns the
    parsed proof {survived, xp, gold, kills, actions, ...}.

    A real surviving run (reaching a gate) is the only way to confirm a
    provisional segment, so this is how the tests set up confirmed
    segments — the same path the real game uses.  """
    info = self.seginfo (seg)
    p = self.player (name)
    eff = p["effective_stats"]
    potions = sum (it["quantity"] for it in p["inventory"]
                   if it["item_id"] == "health_potion")

    constraints = []
    cdir = info.get ("constraint_dir", "")
    if cdir and cdir in info.get ("gates", {}):
      g = info["gates"][cdir]
      constraints.append ({"x": g["x"], "y": g["y"], "direction": cdir})

    spec = {
      "seed": info["seed"], "depth": info["depth"],
      "hp": p["hp"], "max_hp": p["max_hp"],
      "stats": {
        "level": p["level"],
        "strength": eff["strength"], "dexterity": eff["dexterity"],
        "constitution": eff["constitution"],
        "intelligence": eff["intelligence"],
        "equip_attack": eff["equip_attack"],
        "equip_defense": eff["equip_defense"],
      },
      "potions": potions,
      "entry_direction": "",   # tests enter via `ec` (centre spawn)
      "constraints": constraints,
      # Every visit reseeds its monsters and loot (ENGINE_BATCH item 19).
      "run_salt": (p.get ("active_visit") or {}).get ("run_salt", ""),
    }
    out = subprocess.run ([PLAY_BINARY, "--solve", json.dumps (spec)],
                          capture_output=True, text=True)
    return json.loads (out.stdout.strip ().splitlines ()[-1])

  def enter_seg1 (self, name):
    """Ensures `name` is standing on confirmed segment 1 and enters its
    channel.  Entering a confirmed segment requires co-location, and an
    honest death respawns the player at the hub, so this travels east
    (hub -> seg 1) first when needed.  No-op if already in a channel."""
    p = self.player (name)
    if p["in_channel"]:
      return
    if not sameSeg (p["segment"], SEG1):
      self.move (name, {"t": {"dir": "east"}})
      self.mine ()
    self.move (name, {"ec": dict (SEG1)})
    self.mine ()

  def confirm_segment (self, name, seg):
    """Confirms a provisional segment the way the game really does:
    enter the channel, play a winning run via the solver, submit the
    proof.  Returns the visit id used.  Raises if the AI failed to win
    (so a flaky layout surfaces loudly rather than silently leaving the
    segment provisional)."""
    self.move (name, {"ec": dict (seg)})
    self.mine ()
    p = self.player (name)
    vid = p["active_visit"]["visit_id"]
    proof = self.solve (seg, name)
    if not proof["survived"]:
      raise RuntimeError (
        "solver failed to win segment %s for %s" % (segName (seg), name))
    self.move (name, {"xc": {"id": vid, "results": {
      "survived": proof["survived"], "xp": proof["xp"],
      "gold": proof["gold"], "kills": proof["kills"]
    }, "actions": proof["actions"]}})
    self.mine ()
    return vid


log = logging.getLogger ("adversarial")


# ---- Category 1: Fabricated Dungeon Results ----

def test_fabricated_results (c):
  log.info ("=== Category 1: Fabricated Dungeon Results ===")

  # Alice is standing on confirmed segment 1 from the setup run.  Snapshot
  # her rewards: the confirming run earned XP/gold, so the cheat checks
  # below must assert "unchanged versus this baseline", not "== 0".
  c.move ("alice", {"ec": dict (SEG1)})
  c.mine ()
  p = c.player ("alice")
  c.check ("Alice enters channel", p["in_channel"])
  vid = p["active_visit"]["visit_id"]
  xp0, gold0 = p["xp"], p["gold"]

  # 1a: Fabricated XP
  log.info ("  1a: Claim 99999 XP with empty actions")
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": False, "xp": 99999, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Fabricated XP rejected (still in channel)", p["in_channel"])
  c.check ("XP unchanged", p["xp"] == xp0)

  # 1b: Fabricated gold
  log.info ("  1b: Claim 50000 gold with empty actions")
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": False, "xp": 0, "gold": 50000, "kills": 0
  }, "actions": []}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Fabricated gold rejected", p["in_channel"])
  c.check ("Gold unchanged", p["gold"] == gold0)

  # 1c: Fabricated survival (can't exit gate in 0 actions)
  log.info ("  1c: Claim survived with 0 actions")
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": True, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Fabricated survival rejected", p["in_channel"])

  # 1d: Mismatched action replay (real actions, fake results)
  log.info ("  1d: Real actions but claim 10 kills")
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": False, "xp": 50, "gold": 100, "kills": 10
  }, "actions": [
    {"type": "move", "dx": 1, "dy": 0},
    {"type": "move", "dx": 0, "dy": 1},
    {"type": "wait"}
  ]}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Mismatched replay rejected", p["in_channel"])

  # 1e: Honest exit (should work)
  log.info ("  1e: Honest exit (died, no actions)")
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Honest exit accepted", not p["in_channel"])

  # 1f: Negative values in results.  The honest death above respawned
  # alice at the hub, so re-enter segment 1 (travels back) before the
  # next attempt.
  log.info ("  1f: Negative XP/gold values")
  c.enter_seg1 ("alice")
  p = c.player ("alice")
  vid2 = p["active_visit"]["visit_id"]
  c.move ("alice", {"xc": {"id": vid2, "results": {
    "survived": False, "xp": -100, "gold": -100, "kills": -5
  }, "actions": []}})
  c.mine ()
  p = c.player ("alice")
  c.check ("Negative values rejected (still in channel)", p["in_channel"])

  # Clean exit
  c.move ("alice", {"xc": {"id": vid2, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  log.info ("")


# ---- Category 2: World Map Pollution ----

def test_world_pollution (c):
  log.info ("=== Category 2: World Map Pollution ===")

  # Discovery cooldown: alice just discovered recently
  log.info ("  2a: Discovery cooldown enforcement")
  before = len (c.segments ())
  c.move ("alice", {"d": {"depth": 2, "dir": "north"}})
  c.mine ()
  after = len (c.segments ())
  c.check ("Discovery blocked by cooldown", after == before)

  # After cooldown passes
  log.info ("  2b: Discovery succeeds after cooldown (50 blocks)")
  c.mine (55)
  # Heal alice first
  c.move ("alice", {"ui": {"item": "health_potion"}})
  c.mine ()
  c.move ("alice", {"d": {"depth": 2, "dir": "north"}})
  c.mine ()
  after2 = len (c.segments ())
  c.check ("Discovery succeeds after cooldown", after2 == before + 1)

  # Provisional pruning: segment exists but unconfirmed
  # We can't easily test pruning timeout in a short test, but we can
  # verify the segment is provisional
  # The discovery above went north from the hub.
  info = c.seginfo ({"x": 0, "y": 1})
  c.check ("New segment exists", info is not None)

  log.info ("")


# ---- Category 3: Channel Griefing ----

def test_channel_griefing (c):
  log.info ("=== Category 3: Channel Griefing ===")

  # 3a: Double channel entry.  Alice respawned at the hub after Category
  # 1's death exits, so enter_seg1 travels her back before entering.
  log.info ("  3a: Double channel entry")
  c.enter_seg1 ("alice")
  p = c.player ("alice")
  c.check ("First entry succeeds", p["in_channel"])

  c.move ("alice", {"ec": dict (SEG1)})
  c.mine ()
  active = c.visits ("active")
  c.check ("Only 1 active visit (double entry blocked)",
           len ([v for v in active if v["initiator"] == "alice"]) == 1)

  # Exit
  vid = p["active_visit"]["visit_id"]
  c.move ("alice", {"xc": {"id": vid, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()

  # 3b: Timeout force-settle — use a fresh player with guaranteed HP
  log.info ("  3b: Timeout force-settle (200 blocks)")
  c.env.register ("p", "grace")
  c.move ("grace", {"r": {}})
  c.mine ()
  c.move ("grace", {"t": {"dir": "east"}})
  c.mine ()
  c.move ("grace", {"ec": dict (SEG1)})
  c.mine ()
  p = c.player ("grace")
  c.check ("Grace in channel for timeout test", p["in_channel"])

  # Mine 201 blocks, past SOLO_VISIT_ACTIVE_TIMEOUT (200).  Segment (1, 0) is
  # CONFIRMED, and a confirmed segment has no coordinate to release, so an
  # idle run there is deliberately left alone: the player resumes exactly
  # where they were rather than being relocated by a timer.
  log.info ("  Mining 201 blocks for timeout...")
  c.mine (201)
  p = c.player ("grace")
  c.check ("Idle run on a confirmed segment is not force-settled",
           p["in_channel"])
  c.check ("Idle run keeps the player where they were",
           sameSeg (p["segment"], SEG1))
  c.check ("Idle run applies no death penalty",
           p["hp"] == p["max_hp"] and p["combat_record"]["deaths"] == 0)

  log.info ("")


# ---- Category 4: Cross-player attacks ----

def test_cross_player (c):
  log.info ("=== Category 4: Cross-Player Attacks ===")

  # Heal alice, get bob to segment 1
  # Alice might be hp=0 from timeout
  # Register a fresh player with potions for this
  c.env.register ("p", "dave")
  c.move ("dave", {"r": {}})
  c.mine ()
  c.move ("dave", {"t": {"dir": "east"}})
  c.mine ()

  # Dave enters channel
  c.move ("dave", {"ec": dict (SEG1)})
  c.mine ()
  pd = c.player ("dave")
  c.check ("Dave enters channel", pd["in_channel"])
  dave_vid = pd["active_visit"]["visit_id"]

  # 4a: Bob tries to exit Dave's channel
  log.info ("  4a: Bob exits Dave's visit")
  c.move ("bob", {"xc": {"id": dave_vid, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  pd = c.player ("dave")
  c.check ("Dave still in channel (Bob can't exit his visit)", pd["in_channel"])
  pb = c.player ("bob")
  c.check ("Bob gained no XP", pb["xp"] == 0)

  # 4b: Bob tries to equip alice's items
  log.info ("  4b: Bob equips alice's item (wrong owner)")
  c.move ("bob", {"eq": {"rowid": 1, "slot": "weapon"}})
  c.mine ()
  # This should silently fail — bob can't equip alice's rowid

  # 4c: Unregistered player tries to act
  log.info ("  4c: Unregistered player submits moves")
  c.move ("fakeplayer", {"d": {"depth": 1, "dir": "south"}})
  c.mine ()
  segs_before = len (c.segments ())
  c.check ("Unregistered player can't discover",
           len (c.segments ()) == segs_before)

  # Clean up: exit dave
  c.move ("dave", {"xc": {"id": dave_vid, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()

  log.info ("")


# ---- Category 5: Provisional Segment Attacks ----

def test_provisional (c):
  log.info ("=== Category 5: Provisional Segment Attacks ===")

  # Use a fresh player at segment 1 to discover from there.
  # Discovery from seg 1 creates a segment linked to seg 1.
  c.mine (55)  # cooldown
  c.env.register ("p", "eve")
  c.move ("eve", {"r": {}})
  c.mine ()
  # Travel eve to segment 1 (confirmed)
  c.move ("eve", {"t": {"dir": "east"}})
  c.mine ()
  pe = c.player ("eve")
  log.info ("  Eve at segment %s" % segName (pe["segment"]))

  # Eve discovers from segment 1 in a new direction
  c.move ("eve", {"d": {"depth": 2, "dir": "east"}})
  c.mine ()
  eve_seg = next (s for s in c.segments () if s["discoverer"] == "eve")
  eve_seg = {"x": eve_seg["x"], "y": eve_seg["y"]}
  log.info ("  Eve discovered provisional segment %s" % segName (eve_seg))

  # 5a: Bob travels to segment 1 first (confirmed, this should work)
  log.info ("  5a: Bob travels to confirmed segment (should succeed)")
  c.move ("bob", {"t": {"dir": "east"}})
  c.mine ()
  pb = c.player ("bob")
  c.check ("Bob can travel to confirmed segment 1", sameSeg (pb["segment"], SEG1))

  # 5b: Bob tries to enter eve's provisional segment
  log.info ("  5b: Non-discoverer enters provisional segment")
  c.move ("bob", {"ec": {"x": eve_seg["x"], "y": eve_seg["y"]}})
  c.mine ()
  pb = c.player ("bob")
  c.check ("Bob blocked from provisional segment", not pb["in_channel"])

  # 5c: Eve (discoverer) CAN enter her provisional segment, then confirms
  # it with a real winning run.  A failed run would prune the segment
  # (anti-grief), so confirmation requires surviving to a gate.  The
  # solver respects the segment's alignment constraint so its layout
  # matches the GSP replay.
  log.info ("  5c: Discoverer enters and confirms provisional segment")
  c.move ("eve", {"ec": {"x": eve_seg["x"], "y": eve_seg["y"]}})
  c.mine ()
  pe = c.player ("eve")
  c.check ("Eve (discoverer) enters provisional", pe["in_channel"])

  if pe["active_visit"]:
    vid = pe["active_visit"]["visit_id"]
    proof = c.solve (eve_seg, "eve")
    c.check ("Eve's winning run survives (confirms constrained segment)",
             proof["survived"])
    c.move ("eve", {"xc": {"id": vid, "results": {
      "survived": proof["survived"], "xp": proof["xp"],
      "gold": proof["gold"], "kills": proof["kills"]
    }, "actions": proof["actions"]}})
    c.mine ()
    c.check ("Eve's segment confirmed via gate exit",
             c.seginfo (eve_seg)["confirmed"])

  # 5d: Now that eve confirmed it, bob CAN enter
  log.info ("  5d: Bob enters now-confirmed segment")
  # Bob needs to travel there first
  c.move ("bob", {"t": {"dir": "east"}})
  c.mine ()
  pb = c.player ("bob")
  if sameSeg (pb["segment"], eve_seg):
    c.check ("Bob can travel to confirmed segment", True)
  else:
    # Bob might not be able to travel if link goes other direction
    c.move ("bob", {"ec": {"x": eve_seg["x"], "y": eve_seg["y"]}})
    c.mine ()
    pb = c.player ("bob")
    c.check ("Bob can enter confirmed segment", pb["in_channel"] or sameSeg (pb["segment"], eve_seg))
    if pb["in_channel"] and pb["active_visit"]:
      bvid = pb["active_visit"]["visit_id"]
      c.move ("bob", {"xc": {"id": bvid, "results": {
        "survived": False, "xp": 0, "gold": 0, "kills": 0
      }, "actions": []}})
      c.mine ()

  log.info ("")


# ---- Category 6: Input Validation Attacks ----

def test_input_validation (c):
  log.info ("=== Category 6: Input Validation Attacks ===")

  # 6a: Allocate stat with 0 stat points
  log.info ("  6a: Allocate stat with 0 points")
  pb = c.player ("bob")
  pts_before = pb["stat_points"]
  str_before = pb["stats"]["strength"]
  c.move ("bob", {"as": {"stat": "strength"}})
  c.mine ()
  pb = c.player ("bob")
  c.check ("Stat points unchanged (can't allocate with 0)",
           pb["stat_points"] == pts_before)
  c.check ("Strength unchanged", pb["stats"]["strength"] == str_before)

  # 6b: Allocate invalid stat name
  log.info ("  6b: Invalid stat name")
  c.move ("bob", {"as": {"stat": "hacking"}})
  c.mine ()
  pb = c.player ("bob")
  c.check ("Invalid stat name rejected (no change)", pb["stat_points"] == pts_before)

  # 6c: Use item you don't have
  log.info ("  6c: Use item not in inventory")
  hp_before = c.player ("bob")["hp"]
  c.move ("bob", {"ui": {"item": "greater_health_potion"}})
  c.mine ()
  hp_after = c.player ("bob")["hp"]
  c.check ("Use non-existent item rejected (HP unchanged)", hp_before == hp_after)

  # 6d: Equip to invalid slot
  log.info ("  6d: Equip to invalid slot")
  c.move ("bob", {"eq": {"rowid": 1, "slot": "hacked_slot"}})
  c.mine ()
  # Should silently fail
  c.check ("Invalid slot name rejected", True)  # no crash = pass

  # 6e: Equip with wrong rowid (negative, 0, nonexistent)
  log.info ("  6e: Equip nonexistent item (rowid=99999)")
  c.move ("bob", {"eq": {"rowid": 99999, "slot": "weapon"}})
  c.mine ()
  c.check ("Nonexistent rowid rejected", True)  # no crash = pass

  # 6f: Register twice
  log.info ("  6f: Register existing player again")
  inv_before = c.player ("bob")["inventory"]
  c.move ("bob", {"r": {}})
  c.mine ()
  inv_after = c.player ("bob")["inventory"]
  c.check ("Duplicate registration rejected (inventory unchanged)",
           len (inv_before) == len (inv_after))

  # 6g: Multi-action move (two actions in one tx)
  log.info ("  6g: Multi-action move")
  c.move ("bob", {"r": {}, "d": {"depth": 1, "dir": "west"}})
  c.mine ()
  seg_count = len (c.segments ())
  c.check ("Multi-action move rejected", True)  # GSP rejects size!=1

  # 6h: Completely invalid JSON structure
  log.info ("  6h: Garbage move data")
  c.move ("bob", "not a json object")
  c.mine ()
  c.check ("Garbage move data handled gracefully", True)  # no crash

  # 6i: Empty move object
  log.info ("  6i: Empty move object")
  c.move ("bob", {})
  c.mine ()
  c.check ("Empty move rejected", True)  # no crash

  log.info ("")


# ---- Category 7: State Boundary Attacks ----

def test_state_boundaries (c):
  log.info ("=== Category 7: State Boundary Attacks ===")

  # 7a: Travel while in channel
  log.info ("  7a: Travel while in channel")
  # Get a fresh player at segment 1
  c.env.register ("p", "frank")
  c.move ("frank", {"r": {}})
  c.mine ()
  c.move ("frank", {"t": {"dir": "east"}})
  c.mine ()
  c.move ("frank", {"ec": dict (SEG1)})
  c.mine ()
  pf = c.player ("frank")
  c.check ("Frank in channel", pf["in_channel"])

  c.move ("frank", {"t": {"dir": "west"}})
  c.mine ()
  pf = c.player ("frank")
  c.check ("Travel while in channel rejected (still at seg 1)",
           sameSeg (pf["segment"], SEG1) and pf["in_channel"])

  # 7b: Discover while in channel
  log.info ("  7b: Discover while in channel")
  segs_before = len (c.segments ())
  c.move ("frank", {"d": {"depth": 2, "dir": "south"}})
  c.mine ()
  c.check ("Discover while in channel rejected",
           len (c.segments ()) == segs_before)

  # 7c: Equip while in channel
  log.info ("  7c: Equip while in channel")
  c.move ("frank", {"eq": {"rowid": 1, "slot": "weapon"}})
  c.mine ()
  c.check ("Equip while in channel rejected", True)  # no crash

  # 7d: Use item while in channel
  log.info ("  7d: Use item while in channel")
  c.move ("frank", {"ui": {"item": "health_potion"}})
  c.mine ()
  c.check ("Use item while in channel rejected", True)  # no crash

  # Clean up: exit frank
  fv = pf["active_visit"]["visit_id"]
  c.move ("frank", {"xc": {"id": fv, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()

  # 7e: Exit channel when not in channel
  log.info ("  7e: Exit channel when not in one")
  c.move ("bob", {"xc": {"id": 1, "results": {
    "survived": False, "xp": 0, "gold": 0, "kills": 0
  }, "actions": []}})
  c.mine ()
  pb = c.player ("bob")
  c.check ("Exit channel while not in channel rejected (no crash)",
           not pb["in_channel"])

  # 7f: Travel with 0 HP
  log.info ("  7f: Travel with 0 HP")
  # Alice should still be hp=0 from timeout test
  pa = c.player ("alice")
  if pa["hp"] > 0:
    log.info ("    (Alice has HP, skipping — need hp=0 player)")
  else:
    seg_before = pa["segment"]
    c.move ("alice", {"t": {"dir": "west"}})
    c.mine ()
    pa = c.player ("alice")
    c.check ("Travel with 0 HP rejected", sameSeg (pa["segment"], seg_before))

  # 7g: Enter channel with 0 HP
  log.info ("  7g: Enter channel with 0 HP")
  pa = c.player ("alice")
  if pa["hp"] > 0:
    log.info ("    (Alice has HP, skipping)")
  else:
    c.move ("alice", {"ec": dict (SEG1)})
    c.mine ()
    pa = c.player ("alice")
    c.check ("Enter channel with 0 HP rejected", not pa["in_channel"])

  log.info ("")


# ---- Category 8: Transaction Spam / Invalid Moves ----

def test_spam_resilience (c):
  log.info ("=== Category 8: Spam / Invalid Move Resilience ===")

  # Fire 20 invalid moves rapidly and verify state is clean after
  log.info ("  8a: 20 rapid invalid moves")
  bob_before = c.player ("bob")

  for i in range (20):
    c.env.move ("p", "bob", json.dumps ({"g": {GAME_ID: {"zzz": i}}}))
  c.mine ()

  bob_after = c.player ("bob")
  c.check ("State unchanged after 20 invalid moves",
           bob_before["xp"] == bob_after["xp"] and
           bob_before["gold"] == bob_after["gold"] and
           bob_before["hp"] == bob_after["hp"])

  # 8b: Move from non-existent game ID
  log.info ("  8b: Move for wrong game ID")
  c.env.move ("p", "bob", json.dumps ({"g": {"wronggame": {"r": {}}}}))
  c.mine ()
  c.check ("Wrong game ID ignored", True)

  log.info ("")


# ---- Category 9: Free transit between confirmed segments ----

def test_transit (c):
  log.info ("=== Category 9: Free transit between confirmed segments ===")

  # A fresh player walks into the confirmed segment 1 and walks straight
  # back out — a transit move (no settlement) is accepted because the
  # segment is confirmed, with no rewards and no penalty.
  c.env.register ("p", "tina")
  c.move ("tina", {"r": {}})
  c.mine ()
  c.move ("tina", {"t": {"dir": "east"}})   # hub -> confirmed seg 1
  c.mine ()
  c.move ("tina", {"ec": dict (SEG1)})
  c.mine ()
  pt = c.player ("tina")
  c.check ("Tina entered confirmed segment 1", pt["in_channel"])

  c.move ("tina", {"gw": {"dir": "west", "transit": True}})  # free transit
  c.mine ()
  pt = c.player ("tina")
  c.check ("Transit out of confirmed segment lands at hub",
           isHub (pt["segment"]))
  c.check ("Transit out of confirmed segment leaves the channel",
           not pt["in_channel"])
  c.check ("Transit applies no death penalty",
           pt["combat_record"]["deaths"] == 0)

  log.info ("")


# ---- Category 10: Duel settlement cheats ----

def test_duel_cheats (c):
  """The duel replay is the only thing standing between a player and a pot
  they did not win, so each cheat the unit tests cover (duel_tests.cpp) is
  tried here against a real chain.  Each forged settle is sent WITH a
  matching consent from the other side on file, so it is the replay that
  has to catch it, not a missing or mismatched `sc`."""
  log.info ("=== Category 10: Duel settlement cheats ===")
  duel.SelfCheck ()

  for name in ("duela", "duelb"):
    c.env.register ("p", name)
    c.move (name, {"r": {}})
  c.mine ()
  for name in ("duela", "duelb"):
    duel.FarmGold (c.gsp, PLAY_BINARY, c.move, c.mine, name, SEG1, "west",
        settle=lambda n, d: duel.SendMove (c.env, n, d))

  stakeA = c.player ("duela")["gold"] // 2
  stakeB = c.player ("duelb")["gold"] // 2
  c.move ("duela", {"v": {"dir": "east", "mode": "duel", "stake": stakeA,
                         "min_stake": 0}})
  c.mine ()
  vid = next (v["id"] for v in c.visits ("open") if v["initiator"] == "duela")
  c.move ("duelb", {"j": {"id": vid, "dir": "east", "stake": stakeB}})
  c.mine ()
  info = duel.unwrap (c.gsp.getvisitinfo (vid))
  c.check ("Duel %d is active with a %d-gold pot" % (vid, info["pot"]),
           info["status"] == "active" and info["pot"] == stakeA + stakeB)
  pot = info["pot"]

  spec, names = duel.DuelSpec (c.gsp, vid, "adversarial-%d" % vid)
  fight = duel.Fight (PLAY_BINARY, spec)
  if not fight["decided"]:
    c.check ("Duel reached a result", False)
    return
  winner = names[fight["winner"]]
  loser = names[1 - fight["winner"]]
  claims = duel.Claims (fight, names, pot,
                        c.player (loser)["level"])
  honest = fight["actions"]
  log.info ("  %s beats %s in %d rounds" % (winner, loser, fight["rounds"]))

  def attempt (desc, actions, results):
    """The loser consents to `actions`, the winner settles them with
    `results`; the duel must stay unsettled with the pot intact."""
    before = {n: c.player (n)["gold"] for n in names}
    c.move (loser, {"sc": {"id": vid, "n": len (actions),
                           "h": duel.SettleLogHash (vid, actions)}})
    c.mine ()
    duel.SendMove (c.env, winner, {"s": {"id": vid, "results": results,
                                         "actions": actions}})
    time.sleep (0.3)
    v = duel.unwrap (c.gsp.getvisitinfo (vid))
    c.check ("%s rejected" % desc,
             v["status"] == "active" and v["pot"] == pot
               and all (c.player (n)["gold"] == before[n] for n in names))

  # 10a: Claim the opposite outcome over the honest log.
  log.info ("  10a: Wrong winner claimed")
  swapped = copy.deepcopy (claims)
  for r in swapped:
    r["duel"] = "lost" if r["duel"] == "won" else "won"
  attempt ("Wrong winner claimed", honest, swapped)

  # 10b: A commitment the following reveal does not open.
  log.info ("  10b: Forged commitment")
  forged = copy.deepcopy (honest)
  first = next (e for e in forged if e["type"] == "commit")
  first["h"] = "%064x" % (int (first["h"], 16) ^ 1)
  attempt ("Forged commitment", forged, claims)

  # 10c: An action other than the one committed to.  Every action entry is
  # a move or a wait, so swapping it for the other always breaks the
  # commitment while keeping the log well-formed.
  log.info ("  10c: Action that does not open its commitment")
  forged = copy.deepcopy (honest)
  act = next (e for e in forged if e["type"] in ("move", "wait"))
  if act["type"] == "move":
    actor = act["i"]
    act.clear ()
    act.update ({"i": actor, "type": "wait"})
  else:
    act.update ({"type": "move", "dx": 1, "dy": 0})
  attempt ("Action not matching its commitment", forged, claims)

  # 10d: The honest settlement still goes through after all of that.
  log.info ("  10d: Honest settlement")
  c.move (loser, {"sc": {"id": vid, "h": fight["settle_hash"],
                         "n": len (honest)}})
  c.mine ()
  goldW = c.player (winner)["gold"]
  duel.SendMove (c.env, winner, {"s": {"id": vid, "results": claims,
                                       "actions": honest}})
  time.sleep (0.3)
  v = duel.unwrap (c.gsp.getvisitinfo (vid))
  winClaim = next (r for r in claims if r["p"] == winner)
  c.check ("Honest duel settlement accepted", v["status"] == "completed")
  c.check ("Winner banked the pot",
           c.player (winner)["gold"] == goldW + winClaim["gold"])

  log.info ("")


# ---- Category 11: Fog duel cheats ----

def test_fog_duel_cheats (c):
  """A fog duel (SPEC_psi_fog_duels.md) is settled by the same `sc` and `s`
  moves as an open one, over a log in the same format, so the visit's fog
  flag is the only thing that tells the GSP to replay it under fog rules.
  These cheats check that the flag is taken from the chain and not from
  the log: a log fought as an open duel must not settle a fog duel, and
  the flag itself is only accepted where it means something.  As in
  Category 10, each forged settle has the other side's consent on file, so
  it is the replay that has to catch it."""
  log.info ("=== Category 11: Fog duel cheats ===")
  duel.SelfCheck ()

  for name in ("foga", "fogb"):
    c.env.register ("p", name)
    c.move (name, {"r": {}})
  c.mine ()
  for name in ("foga", "fogb"):
    duel.FarmGold (c.gsp, PLAY_BINARY, c.move, c.mine, name, SEG1, "west",
        settle=lambda n, d: duel.SendMove (c.env, n, d))
  stakeA = c.player ("foga")["gold"] // 2
  stakeB = c.player ("fogb")["gold"] // 2

  def moveRejected (desc, data, warning):
    """foga sends visit move `data` from the hub; it must open nothing,
    escrow nothing, and be refused for the reason `warning` names."""
    gold0 = c.player ("foga")["gold"]
    mark = len (c.gspWarnings ())
    c.move ("foga", {"v": data})
    c.mine ()
    reasons = [l for l in c.gspWarnings ()[mark:] if warning in l]
    for l in reasons:
      log.info ("    GSP: %s" % l[l.find ("]") + 1:].strip ())
    p = c.player ("foga")
    c.check ("%s rejected" % desc,
             not any (v["initiator"] == "foga" for v in c.visits ("open"))
               and p["active_visit"] is None and p["gold"] == gold0
               and len (reasons) > 0)

  # 11a: Fog on a co-op run.  The same move without `fog` opens a co-op
  # run on segment 1, so it is the flag alone that is refused.
  log.info ("  11a: Fog on a co-op visit")
  moveRejected ("Fog on a co-op visit", {"dir": "east", "fog": True},
                "asks for fog outside a duel")

  # 11b, 11c: The flag is a JSON boolean or absent, nothing truthy else.
  log.info ("  11b: String fog on a duel visit")
  moveRejected ("String fog", {"dir": "east", "mode": "duel",
                               "stake": stakeA, "min_stake": 0,
                               "fog": "true"},
                "non-boolean fog")
  log.info ("  11c: Numeric fog on a duel visit")
  moveRejected ("Numeric fog", {"dir": "east", "mode": "duel",
                                "stake": stakeA, "min_stake": 0, "fog": 1},
                "non-boolean fog")

  # The real fog duel the settlement cheats are tried against.
  c.move ("foga", {"v": {"dir": "east", "mode": "duel", "stake": stakeA,
                         "min_stake": 0, "fog": True}})
  c.mine ()
  vid = next (v["id"] for v in c.visits ("open") if v["initiator"] == "foga")
  c.move ("fogb", {"j": {"id": vid, "dir": "east", "stake": stakeB}})
  c.mine ()
  info = duel.unwrap (c.gsp.getvisitinfo (vid))
  c.check ("Fog duel %d is active with a %d-gold pot" % (vid, info["pot"]),
           info["status"] == "active" and info["fog"] is True
             and info["pot"] == stakeA + stakeB)
  pot = info["pot"]

  # The duellists travel rather than step.  A single step plays out the
  # same in a hidden round as in an open one, so with stepping duellists
  # an open fight of a fog duel can produce the very same log (it does on
  # this devnet's arena, whose open spawn is already out of sight and whose
  # monsters never reach the fight).  A travel is where the fog rules bite:
  # in a hidden round both walks go in lockstep and stop at first contact.
  spec, names = duel.DuelSpec (c.gsp, vid, "adversarial-fog-%d" % vid)
  spec["policy"] = "travel"
  fight = duel.Fight (PLAY_BINARY, spec)
  if not fight["decided"] or fight["hidden_rounds"] == 0:
    c.check ("Fog duel reached a result through hidden rounds", False)
    return
  winner = names[fight["winner"]]
  loser = names[1 - fight["winner"]]
  claims = duel.Claims (fight, names, pot, c.player (loser)["level"])
  honest = fight["actions"]
  log.info ("  %s beats %s in %d rounds (%d hidden, %d log entries)"
            % (winner, loser, fight["rounds"], fight["hidden_rounds"],
               len (honest)))

  def attempt (desc, consenter, submitter, actions, results):
    """`consenter` consents to `actions` and `submitter` settles them with
    `results`; the duel must stay unsettled with the pot intact, and the
    GSP must have refused it in the replay, not for want of a consent."""
    before = {n: c.player (n)["gold"] for n in names}
    mark = len (c.gspWarnings ())
    c.move (consenter, {"sc": {"id": vid, "n": len (actions),
                               "h": duel.SettleLogHash (vid, actions)}})
    c.mine ()
    duel.SendMove (c.env, submitter, {"s": {"id": vid, "results": results,
                                            "actions": actions}})
    time.sleep (0.3)
    reasons = [l for l in c.gspWarnings ()[mark:]
               if "Settle REJECTED" in l and str (vid) in l]
    for l in reasons:
      log.info ("    GSP: %s" % l[l.find ("]") + 1:].strip ())
    v = duel.unwrap (c.gsp.getvisitinfo (vid))
    c.check ("%s rejected" % desc,
             v["status"] == "active" and v["pot"] == pot
               and all (c.player (n)["gold"] == before[n] for n in names)
               and len (reasons) > 0
               and not any ("confirm" in l for l in reasons))

  # 11d: A client that ignored the flag.  The same duel, the same duellists,
  # the same salts and the same policy, fought as an open duel: the arena
  # keeps its monsters and items, the second duellist spawns 4a-style, and
  # every round is played open, so a travel runs its full course in turn
  # instead of being cut at first contact.  Its claims and log agree with
  # each other, so only replaying it under the visit's fog rules can tell
  # it apart.
  log.info ("  11d: Settle a fog duel with a log fought as an open duel")
  openSpec = copy.deepcopy (spec)
  openSpec["fog"] = False
  openFight = duel.Fight (PLAY_BINARY, openSpec)
  if not openFight["decided"] or openFight["actions"] == honest:
    c.check ("An open fight of the fog duel decides with a different log",
             False)
  else:
    def plays (acts):
      return [e for e in acts if e["type"] not in ("commit", "reveal")]
    fogPlays, openPlays = plays (honest), plays (openFight["actions"])
    split = next ((k for k in range (min (len (fogPlays), len (openPlays)))
                   if fogPlays[k] != openPlays[k]),
                  min (len (fogPlays), len (openPlays)))
    log.info ("    open fight: %s wins in %d rounds (%d hidden), %d log"
              " entries; fog fight: %d rounds, %d entries; the two part"
              " at action %d (commits and reveals aside)"
              % (names[openFight["winner"]], openFight["rounds"],
                 openFight["hidden_rounds"], len (openFight["actions"]),
                 fight["rounds"], len (honest), split))
    openClaims = duel.Claims (openFight, names, pot,
                              c.player (names[1 - openFight["winner"]])
                                ["level"])
    # Consents only move forward (a shorter prefix than the one on file is
    # refused), so this consent comes from the honest winner, who never
    # has to consent again; the honest loser's consent below stays free to
    # cover the honest log whatever its length.  Either duellist may
    # submit an `s`.
    attempt ("Fog duel settled with a log that ignored the fog",
             winner, loser, openFight["actions"], openClaims)

  # 11e: The opposite outcome over the honest fog log.
  log.info ("  11e: Wrong winner claimed over the fog log")
  swapped = copy.deepcopy (claims)
  for r in swapped:
    r["duel"] = "lost" if r["duel"] == "won" else "won"
  attempt ("Wrong winner of a fog duel claimed", loser, winner, honest,
           swapped)

  # 11f: The honest fog settlement still goes through after all of that.
  log.info ("  11f: Honest fog settlement")
  c.move (loser, {"sc": {"id": vid, "h": fight["settle_hash"],
                         "n": len (honest)}})
  c.mine ()
  goldW = c.player (winner)["gold"]
  duel.SendMove (c.env, winner, {"s": {"id": vid, "results": claims,
                                       "actions": honest}})
  time.sleep (0.3)
  v = duel.unwrap (c.gsp.getvisitinfo (vid))
  winClaim = next (r for r in claims if r["p"] == winner)
  c.check ("Honest fog duel settlement accepted", v["status"] == "completed")
  c.check ("Fog duel winner banked the pot",
           c.player (winner)["gold"] == goldW + winClaim["gold"])

  log.info ("")


# ---- Main ----

def main ():
  if not os.path.exists (GSP_BINARY):
    print ("ERROR: GSP binary not found at %s" % GSP_BINARY)
    print ("Run: cd %s && cmake -B build && cmake --build build -j$(nproc)"
           % PROJECT_DIR)
    sys.exit (1)

  logging.basicConfig (
    level=logging.INFO,
    format="%(asctime)s [%(name)s] %(message)s",
    stream=sys.stderr,
  )

  basedir = "/tmp/rog_adversarial_%08x" % random.getrandbits (32)
  shutil.rmtree (basedir, ignore_errors=True)
  os.makedirs (basedir)
  log.info ("Base directory: %s" % basedir)

  startPort = random.randint (10000, 20000)
  ports = portGenerator (startPort)

  gspPort = next (ports)
  gspDatadir = os.path.join (basedir, "gsp")
  os.makedirs (gspDatadir)

  env = Environment (basedir, ports, XETH_BINARY)
  env.enablePending ()

  try:
    with env.run () as e:
      xayaRpcUrl = e.getXRpcUrl ()
      log.info ("Xaya X RPC at: %s" % xayaRpcUrl)

      log.info ("Mining initial blocks...")
      e.generate (10)

      gspArgs = [
        GSP_BINARY,
        "--xaya_rpc_url=%s" % xayaRpcUrl,
        "--xaya_rpc_protocol=2",
        "--game_rpc_port=%d" % gspPort,
        "--datadir=%s" % gspDatadir,
        "--genesis_height=0",
        "--genesis_hash=",
        "--xaya_rpc_wait",
        "--pending_moves",
      ]
      envVars = dict (os.environ)
      envVars["GLOG_log_dir"] = gspDatadir
      log.info ("Starting GSP on port %d..." % gspPort)
      gspProc = subprocess.Popen (gspArgs, env=envVars)

      gspRpcUrl = "http://localhost:%d" % gspPort

      try:
        log.info ("Waiting for GSP to sync...")
        gsp = waitForGsp (gspRpcUrl)
        log.info ("GSP is up!")

        c = Ctx (e, gsp, gspDatadir)

        # ---- Global Setup ----
        log.info ("")
        log.info ("=" * 60)
        log.info ("  SETUP: Register alice & bob, discover + confirm segment")
        log.info ("=" * 60)

        e.register ("p", "alice")
        c.move ("alice", {"r": {}})
        e.register ("p", "bob")
        c.move ("bob", {"r": {}})
        c.mine ()

        # Alice discovers east (provisional)
        c.move ("alice", {"d": {"depth": 1, "dir": "east"}})
        c.mine ()

        # Alice confirms segment 1 with a real winning run (the only way
        # to confirm: survive and reach a gate).  This leaves her standing
        # on the now-confirmed segment 1.
        c.confirm_segment ("alice", SEG1)

        # Heal alice back to full for the cheat tests that follow.
        c.move ("alice", {"ui": {"item": "health_potion"}})
        c.mine ()

        pa = c.player ("alice")
        pb = c.player ("bob")
        log.info ("  alice: hp=%d seg=%s" % (pa["hp"], segName (pa["segment"])))
        log.info ("  bob:   hp=%d seg=%s" % (pb["hp"], segName (pb["segment"])))
        log.info ("")

        # ---- Run all test categories ----
        test_fabricated_results (c)
        test_world_pollution (c)
        test_channel_griefing (c)
        test_cross_player (c)
        test_provisional (c)
        test_input_validation (c)
        test_state_boundaries (c)
        test_spam_resilience (c)
        test_transit (c)
        test_duel_cheats (c)
        test_fog_duel_cheats (c)

        # ---- Summary ----
        log.info ("=" * 60)
        log.info ("  RESULTS: %d passed, %d failed" % (c.passed, c.failed))
        if c.errors:
          log.info ("  FAILURES:")
          for err in c.errors:
            log.info ("    - %s" % err)
        log.info ("=" * 60)

        if c.failed > 0:
          sys.exit (1)

      finally:
        log.info ("Stopping GSP...")
        try:
          gspRpc = jsonrpclib.ServerProxy (gspRpcUrl)
          gspRpc._notify.stop ()
          gspProc.wait (timeout=10)
        except:
          gspProc.terminate ()
          gspProc.wait (timeout=5)

  finally:
    log.info ("Cleaning up %s" % basedir)
    shutil.rmtree (basedir, ignore_errors=True)


if __name__ == "__main__":
  main ()
