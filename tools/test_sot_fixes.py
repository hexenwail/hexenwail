#!/usr/bin/env python3
"""Run #1636 edge cases on data1/progs.dat, data1/progs2.dat and portals/progs.dat."""

from itertools import product
from pathlib import Path
import sys

from test_jsp_sync_fixes import Image, OFS_PARM0, OFS_RETURN, OTHER, ROOT, SELF, WORLD, frames
from test_medusa_head import HeadVM, think_of


class PlayVM(HeadVM):
    def __init__(self, img):
        super().__init__(img)
        self.g[img.glob['self']] = SELF
        self.g[img.glob['other']] = OTHER
        self.setf(img.glob['time'], 10)
        self.real_vectors = True
        self.hits = []
        self.commands = []
        self.removed = []
        for name in ('SUB_UseTargets', 'SUB_CalcMove', 'GotoNextMap', 'ai_face',
                     'skullwiz_run', 'DeathBubbles', 'HomeThink', 'T_Damage',
                     'MakeFlash', 'CreateWhiteSmoke', 'SpawnPuff', 'LightningDamage'):
            if img.has(name):
                self.stubs[img.p.funcbyname[name]] = name

    def builtin(self, num):
        name = self.builtins[num]
        p = OFS_PARM0
        if name == 'stuffcmd':
            self.commands.append((self.g[p], self.s(p + 3)))
        elif name == 'findradius':
            self.g[OFS_RETURN] = OTHER
        elif name == 'vectoyaw':
            self.setf(OFS_RETURN, 0)  # test target lies on +x
        elif name == 'fabs':
            self.setf(OFS_RETURN, abs(self.f(p)))
        elif name in ('centerprint_builtin', 'WriteEntity', 'WriteCoord'):
            self.called.append(name)
        elif name == 'rint':
            self.setf(OFS_RETURN, round(self.f(p)))
        elif name == 'AdvanceFrame':
            start, end = self.f(p), self.f(p + 3)
            frame = self.img.getf(self, SELF, 'frame')
            frame = frame + 1 if start <= frame < end else start
            self.img.setf(self, SELF, 'frame', frame)
            self.setf(OFS_RETURN, 2 if frame == end else int(frame == start))
        elif name == 'traceline' and self.hits:
            ent, x, *media = self.hits.pop(0)
            inopen, inwater = media or (1, 0)
            self.setf(self.img.glob['trace_inopen'], inopen)
            self.setf(self.img.glob['trace_inwater'], inwater)
            self.g[self.img.glob['trace_ent']] = ent
            self.setvec(self.img.glob['trace_endpos'], (x, 0, 0))
            self.setf(self.img.glob['trace_fraction'], 0.25 if ent else 1)
        else:
            if name == 'remove':
                self.removed.append(self.g[p])
            if name == 'setmodel':
                self.img.setent(self, self.g[p], 'model', self.g[p + 3])
            super().builtin(num)

    def raw(self, e, field):
        return self.ents.get(self.fld(e, field), 0)


def triggers(img):
    for fn, effect in [('pressure_touch', 'SUB_UseTargets'), ('control_touch', 'centerprint_builtin'),
                       ('changelevel_touch', 'GotoNextMap')]:
        vm = PlayVM(img)
        img.sets(vm, OTHER, 'classname', 'player')
        img.setv(vm, SELF, 'absmin', (-16, -16, -4))
        img.setv(vm, SELF, 'absmax', (16, 16, 0))
        img.setf(vm, OTHER, 'mass', 75)
        img.setf(vm, SELF, 'mass', 60)
        img.setent(vm, SELF, 'goalentity', 3)
        img.setf(vm, 3, 'last_attack', 10)
        img.sets(vm, SELF, 'map', 'demo2')
        img.setf(vm, SELF, 'inactive', 1)
        img.run(vm, fn)
        assert effect not in vm.called and not vm.raw(OTHER, 'weaponmodel'), fn
        img.setf(vm, SELF, 'inactive', 0)
        img.run(vm, fn)
        assert effect in vm.called, fn
        if fn == 'pressure_touch':
            img.setf(vm, SELF, 'inactive', 1)
            img.run(vm, fn)
            assert vm.called.count(effect) == 1


def monsters(img):
    if not img.has('hydra_blind'):  # progs2 omits these monsters
        return
    for enemy, flags in [(WORLD, 0), (OTHER, 32), (OTHER, 8)]:
        vm = PlayVM(img)
        img.setent(vm, SELF, 'enemy', enemy)
        img.setf(vm, enemy, 'flags', flags)
        img.run(vm, 'hydra_blind')
        assert vm.commands == ([(OTHER, 'df\n')] if flags == 8 else [])
        assert think_of(img, vm, SELF) == img.p.funcbyname['hydra_charge']

    for enabled in (0, 1):
        vm = PlayVM(img)
        vm.cvars['sv_skullblinkcooldown'] = enabled
        img.setf(vm, SELF, 'scale', 1.2)
        img.setent(vm, SELF, 'enemy', OTHER)
        img.setv(vm, SELF, 'absmax', (100, 0, 0))
        img.run(vm, 'skullwiz_blinkin')
        for t in (10, 10.9, 11):
            vm.setf(img.glob['time'], t)
            img.setf(vm, OTHER, 'last_attack', t)
            img.run(vm, 'check_defense_blink')
            assert bool(vm.f(OFS_RETURN)) == (not enabled or t >= 11), (enabled, t)

    for flags in (0, 8, 32):
        vm = PlayVM(img)
        img.setf(vm, OTHER, 'flags', flags)
        img.setf(vm, OTHER, 'movetype', 3)
        img.setv(vm, OTHER, 'absmax', (100, 0, 16))
        img.setv(vm, SELF, 'absmax', (8, 8, 32))
        img.run(vm, 'mezzo_slam')
        assert ('T_Damage' in vm.called) == bool(flags)
        assert (img.getf(vm, OTHER, 'safe_time') > 10) == bool(flags)


    for target, health, solid in [(WORLD, 0, 0), (SELF, 100, 2), (OTHER, 0, 2), (OTHER, 10, 0)]:
        vm = PlayVM(img)
        img.setent(vm, SELF, 'enemy', target)
        img.setent(vm, SELF, 'goalentity', target)
        img.setf(vm, SELF, 'monster_stage', 1)
        img.setv(vm, SELF, 'velocity', (80, 0, 0))
        if target:
            img.setf(vm, target, 'health', health)
            img.setf(vm, target, 'solid', solid)
            img.setf(vm, target, 'flags2', 8)  # even a freed edict can retain FL_ALIVE
        img.run(vm, 'fangel_flyframes')
        assert vm.raw(SELF, 'enemy') == WORLD and vm.raw(SELF, 'goalentity') == WORLD
        assert not vm.raw(SELF, 'velocity') and ('stopSound' in vm.called or 'sound' in vm.called)
        assert think_of(img, vm, SELF) == img.p.funcbyname['fangel_wait']


    vm = PlayVM(img)
    img.setent(vm, SELF, 'oldenemy', OTHER)
    img.setv(vm, OTHER, 'origin', (50, 0, 0))
    img.setf(vm, OTHER, 'flags2', 8)
    img.setf(vm, OTHER, 'health', 50)
    img.setf(vm, OTHER, 'solid', 2)
    img.setfn(vm, SELF, 'th_stand', 'fangel_flyframes')
    img.run(vm, 'fangel_flyframes')
    assert vm.raw(SELF, 'enemy') == vm.raw(SELF, 'goalentity') == OTHER
    assert vm.raw(SELF, 'oldenemy') == WORLD


def angel_beam(img):
    if not img.has('fangel_wingframes'):
        return
    wing = frames(ROOT / 'gamecode/hc/h2/fangel.hc')
    for clear_shots in (0, 3, 10):
        vm = PlayVM(img)
        img.sets(vm, SELF, 'classname', 'monster_fallen_angel_lord')
        img.setent(vm, SELF, 'enemy', OTHER)
        img.setf(vm, OTHER, 'flags2', 8)  # FL_ALIVE
        img.setf(vm, OTHER, 'solid', 2)
        img.setf(vm, OTHER, 'health', 100)
        img.setv(vm, OTHER, 'origin', (100, 0, 0))
        img.setv(vm, OTHER, 'absmax', (200, 0, 0))
        for pane in (3, 4):
            img.setf(vm, pane, 'thingtype', 17)
            img.setf(vm, pane, 'takedamage', 1)
        vm.hits = [(3, 20), (4, 40), (WORLD, 100)]
        img.run(vm, 'visible', OTHER)
        assert vm.f(OFS_RETURN)

        # A clear beam repeats up to ten times. Even a visible enemy
        # behind glass must let the animation progress past the volley.
        img.setf(vm, SELF, 'frame', wing['fwing20'])
        vm.hits = [(WORLD, 100)] * clear_shots
        if clear_shots < 10:
            vm.hits.extend([(3, 20), (4, 40)])
        img.setfn(vm, SELF, 'think', 'fangel_wingframes')
        for _ in range(clear_shots + 2):
            vm.call(think_of(img, vm, SELF))
        assert vm.called.count('LightningDamage') == clear_shots
        assert img.getf(vm, SELF, 'frame') == wing['fwing22']
        assert img.getf(vm, SELF, 'shoot_cnt') == 0


def sight(img):
    for layers, visible in [(0, True), (2, True), (8, True), (9, False)]:
        vm = PlayVM(img)
        img.setv(vm, OTHER, 'origin', (100, 0, 0))
        for i in range(layers):
            img.setf(vm, 3 + i, 'thingtype', 16 + i % 5)
            img.setf(vm, 3 + i, 'takedamage', 1)
            vm.hits.append((3 + i, 10 * (i + 1)))
        vm.hits.append((WORLD, 100))
        img.run(vm, 'visible', OTHER)
        assert bool(vm.f(OFS_RETURN)) == visible, layers
    for material, damage, x in [(2, 1, 10), (17, 0, 10), (17, 1, 0), (17, 1, -1),
                                (21, 1, 10), (22, 1, 10), (23, 1, 10), (24, 1, 10)]:
        vm = PlayVM(img)
        img.setv(vm, OTHER, 'origin', (100, 0, 0))
        img.setf(vm, 3, 'thingtype', material)
        img.setf(vm, 3, 'takedamage', damage)
        vm.hits = [(3, x), (WORLD, 100)]
        img.run(vm, 'visible', OTHER)
        assert not vm.f(OFS_RETURN), (material, damage, x)


    for hits, want in [([(3, 20), (3, 40)], False), ([(OTHER, 20)], True)]:
        vm = PlayVM(img)
        img.setv(vm, OTHER, 'origin', (100, 0, 0))
        for e in (OTHER, 3):
            img.setf(vm, e, 'thingtype', 17)
            img.setf(vm, e, 'takedamage', 1)
        vm.hits = hits + [(WORLD, 100)]
        img.run(vm, 'visible', OTHER)
        assert bool(vm.f(OFS_RETURN)) == want and len(vm.hits) == 1

    # CheckAttack must reject an air/water crossing even when the two
    # contents are reported on different segments of the line of sight.
    air, water = (1, 0), (0, 1)
    for first, middle, last in product((air, water), repeat=3):
        vm = PlayVM(img)
        img.setent(vm, SELF, 'enemy', OTHER)
        img.setfn(vm, SELF, 'th_melee', 'SUB_Null')
        img.setv(vm, OTHER, 'absmax', (200, 0, 0))
        for pane in (3, 4):
            img.setf(vm, pane, 'thingtype', 17)
            img.setf(vm, pane, 'takedamage', 1)
        vm.hits = [(3, 20, *first), (4, 40, *middle), (OTHER, 100, *last)]
        img.run(vm, 'CheckAttack')
        assert bool(vm.f(OFS_RETURN)) == (first == middle == last), (first, middle, last)


def projectiles(img):
    for fn in ('GrenadeTouch2', 'StickMineTouch', 'BalBoltTouch', 'CB_BoltHit'):
        vm = PlayVM(img)
        vm.contents = -6
        vm.g[img.glob['other']] = WORLD
        img.setent(vm, SELF, 'owner', OTHER)
        img.run(vm, fn)
        assert vm.removed == [SELF] and 'sound' not in vm.called and not vm.thinks, fn


    for fn, effect in [('BalBoltTouch', 'chunk_death'), ('GrenadeTouch2', 'sound'),
                       ('StickMineTouch', 'SpawnPuff'), ('CB_BoltHit', 'MakeFlash')]:
        vm = PlayVM(img)
        vm.g[img.glob['other']] = WORLD
        img.setent(vm, SELF, 'owner', OTHER)
        img.sets(vm, SELF, 'classname', 'bolt')
        img.run(vm, fn)
        assert effect in vm.called, fn

    for damage in (3, 40):
        vm = PlayVM(img)
        vm.contents = -6
        vm.g[img.glob['other']] = WORLD
        img.setent(vm, SELF, 'owner', OTHER)
        img.setf(vm, SELF, 'dmg', damage)
        img.setf(vm, SELF, 'lifetime', 11)
        img.run(vm, 'MeteorTouch')
        assert not vm.removed and not vm.thinks
        vm.setf(img.glob['time'], 12)
        img.run(vm, 'MeteorThink')
        assert vm.removed == [SELF] and 'sound' not in vm.called

    # A dry wall never had health; the bolt must wait there for its fuse.
    vm = PlayVM(img)
    vm.g[img.glob['other']] = WORLD
    img.setent(vm, SELF, 'owner', OTHER)
    img.sets(vm, SELF, 'classname', 'flaming arrow')
    img.run(vm, 'CB_BoltHit')
    vm.call(think_of(img, vm, SELF))
    assert img.getf(vm, SELF, 'movetype') == 8  # MOVETYPE_NOCLIP
    vm.setf(img.glob['time'], img.getf(vm, SELF, 'wait'))
    vm.call(think_of(img, vm, SELF))
    assert think_of(img, vm, SELF) == img.p.funcbyname['DarkExplosion']

    # Removing a living host releases a mine once, not on every think.
    vm = PlayVM(img)
    img.sets(vm, SELF, 'classname', 'stickmine')
    img.setent(vm, SELF, 'enemy', OTHER)
    img.setf(vm, SELF, 'health', 50)
    img.setf(vm, OTHER, 'health', 50)
    img.setf(vm, OTHER, 'solid', 2)
    img.setf(vm, OTHER, 'modelindex', 1)
    img.setv(vm, OTHER, 'origin', (16, 0, 0))
    img.setf(vm, SELF, 'wait', 11)
    img.run(vm, 'CB_BoltStick')
    assert img.getf(vm, SELF, 'origin_x') == 16
    img.setf(vm, OTHER, 'solid', 0)
    img.setf(vm, OTHER, 'modelindex', 0)
    img.run(vm, 'CB_BoltStick')
    assert img.getf(vm, SELF, 'movetype') == 10  # MOVETYPE_BOUNCE
    img.setv(vm, SELF, 'velocity', (0, 0, -200))
    img.run(vm, 'CB_BoltStick')
    assert img.getf(vm, SELF, 'velocity_z') == -200

    # Contact and death can both preempt the next flight think.
    for fn in ('CB_BoltHit', 'CB_BoltStick', 'DarkExplosion', 'MultiExplode'):
        vm = PlayVM(img)
        vm.contents = -3
        img.sets(vm, SELF, 'classname', 'flaming arrow')
        img.setent(vm, SELF, 'owner', 3)
        img.setent(vm, SELF, 'enemy', OTHER)
        img.sets(vm, OTHER, 'classname', 'player')
        img.setf(vm, OTHER, 'health', 100)
        img.setf(vm, OTHER, 'takedamage', 1)
        img.setf(vm, SELF, 'wait', 11)
        img.run(vm, fn)
        assert img.p.string(vm.raw(SELF, 'classname')) == 'bolt', fn
        if fn in ('DarkExplosion', 'MultiExplode'):
            assert 'chunk_death' in vm.called, fn
        else:
            vm.setf(img.glob['time'], 13)
            img.run(vm, 'CB_BoltStick')
            assert think_of(img, vm, SELF) == img.p.funcbyname['FallAndRemove'], fn

    for powered, launch, flight in [(0, -1, -3), (1, -1, -1), (1, -3, -1),
                                     (1, -4, -1), (1, -1, -3), (1, -1, -4)]:
        vm = PlayVM(img)
        vm.contents = launch
        vm.setf(OFS_PARM0 + 3, powered)
        img.run(vm, 'FireCB_Bolt')
        bolt = vm.next_ent
        vm.g[img.glob['self']] = bolt
        vm.call(think_of(img, vm, bolt))
        vm.call(think_of(img, vm, bolt))
        vm.contents = flight
        for _ in range(4):
            vm.call(think_of(img, vm, bolt))
        flaming = powered and launch == flight == -1
        assert img.p.string(vm.raw(bolt, 'classname')) == ('flaming arrow' if flaming else 'bolt')
        if not flaming:
            assert vm.raw(bolt, 'th_die') == img.p.funcbyname['chunk_death']
            assert not img.getf(vm, bolt, 'dmg')
            if powered:
                assert img.p.string(vm.raw(bolt, 'model')) == 'models/NFarrow.mdl'
        assert bool(int(img.getf(vm, bolt, 'drawflags')) & 4) == bool(flaming)
        assert vm.called.count('DeathBubbles') == int(powered and not flaming)


if __name__ == '__main__':
    for path in sys.argv[1:]:
        image = Image(Path(path))
        for case in (triggers, monsters, angel_beam, sight, projectiles):
            case(image)
        print('PASS', path, 'Storm over Thyrion fixes (#1636)')
