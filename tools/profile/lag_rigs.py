"""Rigs to time posing with, built from made-up shapes, the same for the same seed.

    LAG_RIG=figure LAG_OUT=<file.oanim> OpenAnimate --background --python tools/profile/lag_rigs.py

LAG_RIG: `figure` (about a hundred layers with some of everything: masks of both kinds, one inside another, on groups and
moved by bones; every bone constraint, chained, under parents that turn and stretch; bones, sliders and 2 Axis
Controllers playing actions, with a fix between them; every deform, on layers and groups; switches, brushed lines, gradients,
lines placed Inside and Outside or under another drawing's, frame-by-frame layers), `figures` (three of them), `crowd`
(one, with a great many plain drawings on its bones), `pencils` (one, with hundreds of pencil lines), or one thing at a time on a plain figure: any of PARTS, or several
joined by `+` (`cage+shape_mask`). LAG_SEED: another figure (1).

The bones to pose are named for what they do: Knob (a 2 Axis Controller), Turner and Slider (action bones), Aim (what the
eyes look at), Hand_Goal (what the arm's IK reaches for), Hips and Chest (parents of much)."""

import math
import os
import random

import oanim

ops, layers = oanim.ops, oanim.data.layers
DONE = {'FINISHED'}
PARTS = ("shape_mask", "alpha_mask", "nested_mask", "group_mask", "constraints", "dynamics", "actions", "fixes", "weights",
         "mesh", "mesh_group", "cage", "cage_group", "curve", "follow", "resample", "boolean", "bevel", "switch", "brushes",
         "gradient", "line_under", "line_align", "frames")
COLORS = ((0.93, 0.62, 0.35, 1.0), (0.30, 0.52, 0.80, 1.0), (0.55, 0.78, 0.45, 1.0), (0.85, 0.35, 0.42, 1.0),
          (0.95, 0.86, 0.52, 1.0), (0.52, 0.40, 0.70, 1.0))
INK = (0.12, 0.10, 0.14, 1.0)


def must(result, *what):
    assert result == DONE, (result, what)


class Figure:
    """One character: a bone layer with its drawings, at `x`, its layers' names ending in `tag`."""

    def __init__(self, rng, tag, x, parts, plain=0, penciled=False):
        self.rng, self.tag, self.x, self.parts, self.plain = rng, tag, x, parts, plain
        self.penciled = penciled
        self.doc = oanim.data.document

    def has(self, part):
        return part in self.parts

    def find(self, name):
        return next(l for l in layers.all() if l.name == name + self.tag)

    @property
    def rig(self):
        return self.find("Rig")

    # --- Drawings --------------------------------------------------------------------------------------------------

    def layer(self, name, group="Rig"):
        layers.active = self.find(group)
        must(ops.layer.new())
        l = layers.active
        l.name = name + self.tag
        if l.parent is None or l.parent.name != group + self.tag:
            must(ops.layer.move_to_group(group=str(self.find(group).id)), name)
        return self.find(name)

    def group(self, name, parent="Rig"):
        layers.active = self.find(parent)
        must(ops.layer.new_group())
        l = layers.active
        l.name = name + self.tag
        if l.parent is None or l.parent.name != parent + self.tag:
            must(ops.layer.move_to_group(group=str(self.find(parent).id)), name)
        return self.find(name)

    def look(self, l, width=0.014, line=INK, fill=None, **more):
        for i in range(len(l.shapes)):
            style = dict(line=line, line_width=width, **more)
            if fill:
                style["fill"] = fill
            l.set_shape_style(i, **style)

    def blob(self, name, at, size, group="Rig", n=10, fill=None, width=0.014, wobble=0.12):
        """A closed, filled, lumpy outline of `n` points."""
        l = self.layer(name, group)
        turn = self.rng.random()
        points = []
        for k in range(n):
            a = 2 * math.pi * (k + turn) / n
            r = 1.0 + self.rng.uniform(-wobble, wobble)
            points.append((self.x + at[0] + size[0] * r * math.cos(a), at[1] + size[1] * r * math.sin(a)))
        l.add_curve(points, closed=True, fill=True)
        self.look(l, width, fill=fill or self.rng.choice(COLORS))
        return l

    def strokes(self, name, at, size, count, group="Rig", n=6, width=0.012):
        """Open lines across a box."""
        l = self.layer(name, group)
        for k in range(count):
            y = at[1] + size[1] * (2.0 * (k + 0.5) / count - 1.0)
            l.add_curve([(self.x + at[0] + size[0] * (2.0 * i / (n - 1) - 1.0),
                          y + size[1] * 0.12 * math.sin(i * 1.7 + k + self.rng.random())) for i in range(n)])
        self.look(l, width)
        return l

    # --- Bones -----------------------------------------------------------------------------------------------------

    def bone(self, name, head, tail, parent=""):
        layers.active = self.rig
        ops.armature.select_none()
        must(ops.armature.bone_add(name=name, head_x=str(self.x + head[0]), head_y=str(head[1]),
                                   tail_x=str(self.x + tail[0]), tail_y=str(tail[1]), parent=parent), name)

    def on_bone(self, name, bone):
        layers.active = self.find(name)
        must(ops.layer.parent_bone_set(bone=bone), name, bone)

    def constraint(self, bone, kind, **settings):
        layers.active = self.rig
        must(ops.armature.constraint_add(type=kind, bone=bone), kind, bone)
        index = len(self.rig.bone_constraints(bone)) - 1
        if settings:
            self.rig.bone_constraint_set(bone, index, **settings)

    def bones(self):
        self.doc.frame_current = 0
        layers.active = layers.all()[0]
        must(ops.layer.new_bone())
        layers.active.name = "Rig" + self.tag
        for name, head, tail, parent in (
                ("Hips", (0.0, -0.45), (0.0, -0.25), ""), ("Chest", (0.0, -0.25), (0.0, 0.05), "Hips"),
                ("Head", (0.0, 0.05), (0.0, 0.45), "Chest"),
                ("Eye_L", (-0.10, 0.30), (-0.10, 0.36), "Head"), ("Eye_R", (0.10, 0.30), (0.10, 0.36), "Head"),
                ("Lid_L", (-0.10, 0.38), (-0.04, 0.38), "Head"), ("Lid_R", (0.10, 0.38), (0.16, 0.38), "Head"),
                ("Jaw", (0.0, 0.16), (0.0, 0.10), "Head"),
                ("Hair_A", (0.0, 0.55), (0.12, 0.62), "Head"), ("Hair_B", (0.12, 0.62), (0.26, 0.60), "Hair_A"),
                ("Hair_C", (0.26, 0.60), (0.38, 0.50), "Hair_B"),
                ("Arm_L", (-0.18, 0.0), (-0.36, -0.12), "Chest"), ("Fore_L", (-0.36, -0.12), (-0.46, -0.32), "Arm_L"),
                ("Hand_L", (-0.46, -0.32), (-0.50, -0.40), "Fore_L"),
                ("Arm_R", (0.18, 0.0), (0.36, -0.12), "Chest"), ("Fore_R", (0.36, -0.12), (0.46, -0.32), "Arm_R"),
                ("Hand_R", (0.46, -0.32), (0.50, -0.40), "Fore_R"),
                ("Aim", (0.0, 0.85), (0.0, 0.92), ""), ("Hand_Goal", (-0.62, -0.42), (-0.62, -0.34), ""),
                ("Turner", (0.62, 0.55), (0.76, 0.55), ""), ("Slider", (0.62, 0.30), (0.62, 0.42), ""),
                ("Knob", (0.70, 0.05), (0.70, 0.15), "")):
            self.bone(name, head, tail, parent)

    def constraints(self):
        if self.has("constraints"):
            for side in "LR":
                self.constraint("Eye_" + side, "LOOK_AT", target="Aim")
                self.constraint("Lid_" + side, "COPY_ANGLE", target="Eye_" + side, influence=0.5)
                self.constraint("Eye_" + side, "LIMIT_ANGLE", min_angle=-0.7, max_angle=0.7)
            layers.active = self.rig
            must(ops.armature.ik_end_add(bone="Fore_L"))
            self.rig.bone_constraint_set("Fore_L", 0, target="Hand_Goal")
            self.constraint("Hand_R", "COPY_ANGLE", target="Hand_L")
            self.constraint("Jaw", "COPY_POSITION", target="Hand_Goal", influence=0.05)
            self.constraint("Arm_R", "MAINTAIN_VOLUME")
        if self.has("dynamics"):
            for name in ("Hair_A", "Hair_B", "Hair_C"):
                self.constraint(name, "DYNAMICS")

    # --- Actions ---------------------------------------------------------------------------------------------------

    def action(self, name, frame, pose, bone_action=""):
        """An action whose keys on `frame` are what `pose` does (an action bone's: `bone_action`, keyed by the pose)."""
        layers.active = self.rig
        if bone_action:
            must(ops.anim.action_new(name=bone_action, action_bone="1"), name)
        else:
            must(ops.anim.action_new(name=name), name)
        made = self.doc.action
        self.doc.frame_current = frame
        pose()
        self.doc.frame_current = frame + 1
        must(ops.anim.action_set(name=""))
        self.doc.frame_current = 0
        return made

    def bend(self, names, by, points=3):
        """Some points of each of these drawings moved, turned or stretched a little each their own way."""
        for name in names:
            l = self.find(name)
            if l.type != "VECTOR" or not l.points:
                l.rotation = l.rotation + by * 0.8
                continue
            for k in range(points):
                i = self.rng.randrange(len(l.points))
                x, y = l.points[i][:2]
                l.set_point(i, (x + by * self.rng.uniform(-1, 1), y + by * self.rng.uniform(-1, 1)))

    def actions(self, driven, shapes):
        """The Knob's four sides, the Turner's and the Slider's, all on the same drawings, cages and bones."""
        if not self.has("actions"):
            return
        rig = lambda: self.rig
        angle = lambda b: next(k for k in rig().bones if k["name"] == b)["angle"]
        sides = {}
        for side, by in (("RIGHT", 0.10), ("LEFT", -0.10), ("UP", 0.07), ("DOWN", -0.07)):
            def pose(side=side, by=by):
                self.bend(shapes, by)
                self.bend(driven[::2] if side in ("RIGHT", "LEFT") else driven[1::2], by * 0.4)
                rig().bone_set("Head", angle=angle("Head") - by * (2.0 if side in ("RIGHT", "LEFT") else 0.5))
            sides[side] = self.action("Look %s%s" % (side.title(), self.tag), 24, pose)
        layers.active = self.rig
        ops.armature.select_none()
        self.rig.select_bone("Knob")
        must(ops.armature.bone_convert(type="CONTROLLER_2D"))
        for side, name in sides.items():
            must(ops.armature.controller_side(side=side, action=name), side)

        def turned():
            rig().bone_set("Turner", angle=angle("Turner") + 1.2)
            self.bend(shapes[:1] + driven[:12], 0.05)
            rig().bone_set("Chest", angle=angle("Chest") + 0.2, scale=(0.95, 1.15))
        self.action("Turner", 24, turned, bone_action="Turner")
        if self.has("fixes"):
            layers.active = self.rig
            rig().bone_set("Turner", angle=angle("Turner"))
            self.doc.frame_current = 12
            rig().select_bone("Knob")
            rig().select_bone("Turner", extend=True)
            must(ops.armature.bone_fix_new(bones="Knob,Turner"))
            self.bend(driven[3:9], 0.04)
            self.doc.frame_current += 1
            must(ops.anim.action_set(name=""))
            self.doc.frame_current = 0

    # --- The figure ------------------------------------------------------------------------------------------------

    def modifier(self, name, kind, shape=None, **settings):
        layers.active = self.find(name)
        must(ops.object.modifier_add(type=kind), kind, name)
        l = self.find(name)
        index = len(l.modifiers) - 1
        if shape:
            target = self.find(shape)
            settings = dict(layer=target.name, shape=target.shapes[0][0], **settings)
        if settings:
            l.modifier_set(index, **settings)

    def mask(self, name, source, mode="ADD", kind="SHAPE", **more):
        layers.active = self.find(name)
        must(ops.mask.add(sources=source + self.tag, mode=mode, kind=kind, **more), name, source)

    def build(self):
        rng = self.rng
        self.bones()
        driven, shapes = [], []
        # The body: a torso with folds on it, each arm of two parts bent by its bones.
        self.group("Body")
        self.blob("Torso", (0.0, -0.18), (0.17, 0.24), "Body", 12)
        self.blob("Belt", (0.0, -0.36), (0.17, 0.04), "Body", 8)
        for k in range(6):
            self.strokes("Fold_%d" % k, (rng.uniform(-0.08, 0.08), -0.30 + 0.07 * k), (0.10, 0.02), 2, "Body")
        for side, s in (("L", -1), ("R", 1)):
            self.group("Arm_Group_" + side)
            self.blob("Sleeve_" + side, (s * 0.27, -0.06), (0.11, 0.07), "Arm_Group_" + side)
            self.blob("Forearm_" + side, (s * 0.41, -0.22), (0.06, 0.11), "Arm_Group_" + side)
            self.blob("Palm_" + side, (s * 0.48, -0.36), (0.05, 0.05), "Arm_Group_" + side)
            for k in range(4):
                self.blob("Finger_%s%d" % (side, k), (s * 0.48 + 0.022 * (k - 1.5), -0.42), (0.010, 0.035),
                          "Arm_Group_" + side, 6)
            self.on_bone("Sleeve_" + side, "Arm_" + side)
            self.on_bone("Forearm_" + side, "Fore_" + side)
            for part in ["Palm_" + side] + ["Finger_%s%d" % (side, k) for k in range(4)]:
                self.on_bone(part, "Hand_" + side)
        # The head: skin, features in groups of their own, hair before and behind.
        self.group("Head_Group")
        self.group("Hair_Back", "Head_Group")
        for k in range(8):
            self.blob("Lock_%d" % k, (-0.22 + 0.063 * k, 0.44), (0.05, 0.16), "Hair_Back", 9)
            driven.append("Lock_%d" % k)
        self.blob("Skin", (0.0, 0.30), (0.24, 0.25), "Head_Group", 14, fill=COLORS[0])
        self.group("Features", "Head_Group")
        for side, s in (("L", -1), ("R", 1)):
            g = "Eye_Group_" + side
            self.group(g, "Features")
            self.blob("White_" + side, (s * 0.10, 0.31), (0.065, 0.05), g, 10, fill=(1.0, 1.0, 1.0, 1.0), wobble=0.03)
            self.blob("Iris_" + side, (s * 0.10, 0.31), (0.032, 0.036), g, 8, fill=COLORS[1], wobble=0.02)
            self.blob("Pupil_" + side, (s * 0.10, 0.31), (0.014, 0.016), g, 6, fill=INK, wobble=0.02)
            self.blob("Shine_" + side, (s * 0.10 + 0.012, 0.325), (0.007, 0.007), g, 5, fill=(1.0, 1.0, 1.0, 0.8))
            self.blob("Lid_Shape_" + side, (s * 0.10, 0.355), (0.075, 0.022), g, 8, fill=COLORS[0])
            self.strokes("Lashes_" + side, (s * 0.10, 0.365), (0.06, 0.012), 3, g)
            self.strokes("Brow_" + side, (s * 0.10, 0.42), (0.06, 0.008), 1, g, width=0.022)
            for part in ("Iris_", "Pupil_", "Shine_"):
                self.on_bone(part + side, "Eye_" + side)
            self.on_bone("Lid_Shape_" + side, "Lid_" + side)
            driven += [p + side for p in ("White_", "Lashes_", "Brow_")]
        self.group("Mouth_Group", "Features")
        self.blob("Mouth", (0.0, 0.165), (0.07, 0.03), "Mouth_Group", 10, fill=(0.45, 0.12, 0.16, 1.0), wobble=0.03)
        self.blob("Teeth", (0.0, 0.182), (0.05, 0.012), "Mouth_Group", 8, fill=(1.0, 1.0, 1.0, 1.0))
        self.blob("Tongue", (0.0, 0.150), (0.035, 0.016), "Mouth_Group", 8, fill=COLORS[3])
        self.blob("Nose", (0.0, 0.235), (0.018, 0.024), "Features", 7)
        for k in range(6):
            self.strokes("Freckles_%d" % k, (-0.12 + 0.048 * k, 0.225), (0.012, 0.012), 2, "Features", 3)
            driven.append("Freckles_%d" % k)
        driven += ["Mouth", "Teeth", "Tongue", "Nose", "Skin"]
        self.group("Hair_Front", "Head_Group")
        for k in range(10):
            self.blob("Bang_%d" % k, (-0.20 + 0.044 * k, 0.47 + 0.02 * math.sin(k)), (0.035, 0.09), "Hair_Front", 8)
            self.strokes("Strand_%d" % k, (-0.20 + 0.044 * k, 0.47), (0.02, 0.07), 2, "Hair_Front")
            driven += ["Bang_%d" % k, "Strand_%d" % k]
        self.on_bone("Head_Group", "Head")
        self.blob("Tail_Hair", (0.20, 0.60), (0.18, 0.05), "Rig", 14)
        self.group("Extras")
        # Shapes that bend others, hidden from renders.
        self.group("Benders", "Head_Group")

        def bender(name):
            l = self.find(name)
            l.render_visible = False
            shapes.append(name)

        def grid(name, at, size, columns, rows):
            l = self.layer(name, "Benders")
            must({'FINISHED'} if l.add_primitive("GRID", [(self.x + at[0] - size[0], at[1] - size[1]),
                                                           (self.x + at[0] + size[0], at[1] + size[1])],
                                                 columns=columns, rows=rows) else {'CANCELLED'}, name)
            bender(name)
        if self.has("mesh") or self.has("mesh_group") or self.has("follow"):
            grid("Face_Grid", (0.0, 0.31), (0.29, 0.30), 4, 4)
        if self.has("mesh_group"):
            grid("Bangs_Grid", (0.0, 0.47), (0.28, 0.14), 4, 2)
        if self.has("cage") or self.has("cage_group"):
            self.blob("Mouth_Cage", (0.0, 0.165), (0.11, 0.06), "Benders", 6, wobble=0.0)
            bender("Mouth_Cage")
        if self.has("curve"):
            l = self.layer("Hair_Line", "Benders")
            l.add_curve([(self.x + 0.02, 0.60), (self.x + 0.14, 0.61), (self.x + 0.26, 0.60), (self.x + 0.38, 0.59)])
            bender("Hair_Line")
        # What bends what.
        if self.has("resample"):
            for name in ("Skin", "Torso", "Tail_Hair", "Lock_0", "Lock_7"):
                self.modifier(name, "RESAMPLE")
        if self.has("bevel"):
            for name in ("Belt", "Torso"):
                self.modifier(name, "BEVEL")
        if self.has("mesh_group"):
            self.modifier("Features", "MESH_DEFORM", "Face_Grid")
            self.modifier("Hair_Front", "MESH_DEFORM", "Bangs_Grid")
        if self.has("mesh"):
            for name in ("Skin", "Lock_1", "Lock_3", "Lock_5"):
                self.modifier(name, "MESH_DEFORM", "Face_Grid")
        if self.has("cage_group"):
            self.modifier("Mouth_Group", "CAGE_DEFORM", "Mouth_Cage")
        if self.has("cage"):
            for name in ("Freckles_2", "Freckles_3"):
                self.modifier(name, "CAGE_DEFORM", "Mouth_Cage", cage_method="OUTLINE")
        if self.has("curve"):
            self.modifier("Tail_Hair", "CURVE_DEFORM", "Hair_Line")
        if self.has("follow"):
            for k in range(4):
                self.modifier("Freckles_%d" % (k if k < 2 else k + 2), "FOLLOW_DEFORM", "Face_Grid")
        if self.has("boolean"):
            for whole, part in (("Skin", "Nose"), ("Torso", "Belt"), ("Lid_Shape_L", "White_L")):
                layers.active = self.find(whole)
                must(ops.object.modifier_add(type="BOOLEAN", targets=part + self.tag), whole)
        # What hides what.
        if self.has("shape_mask"):
            for side in "LR":
                for part in ("Iris_", "Pupil_", "Shine_"):
                    self.mask(part + side, "White_" + side)
            for name in ("Teeth", "Tongue"):
                self.mask(name, "Mouth")
            for k in range(6):
                self.mask("Fold_%d" % k, "Torso")
        if self.has("alpha_mask"):
            for k in range(0, 10, 2):
                self.mask("Strand_%d" % k, "Bang_%d" % k, kind="ALPHA")
        if self.has("nested_mask"):
            self.mask("White_L", "Skin")
            self.mask("White_R", "Skin", kind="ALPHA")
        if self.has("group_mask"):
            self.mask("Hair_Back", "Skin", mode="SUBTRACT")
            self.mask("Features", "Skin")
        # Looks.
        if self.has("line_align"):
            for k in range(8):
                self.look(self.find("Lock_%d" % k), 0.03, line_align="INSIDE" if k % 2 else "OUTSIDE")
        if self.has("gradient"):
            for k in range(2):
                layers.active = self.find("Extras")
                must(ops.layer.new_gradient())
                layers.active.name = "Glow_%d%s" % (k, self.tag)
                l = layers.active
                if l.parent is None or l.parent.name != "Extras" + self.tag:
                    must(ops.layer.move_to_group(group=str(self.find("Extras").id)))
                self.find("Glow_%d" % k).opacity = 0.4
                self.mask("Glow_%d" % k, "Torso" if k else "Skin")
        if self.has("switch"):
            layers.active = self.find("Features")
            must(ops.layer.new_switch())
            layers.active.name = "Marks" + self.tag
            must(ops.layer.move_to_group(group=str(self.find("Features").id)))
            for k in range(4):
                self.blob("Mark_%d" % k, (0.0, 0.40), (0.02 + 0.005 * k, 0.03), "Marks", 6)
        # Weights: drawings on several bones, their points averaged between them.
        if self.has("weights"):
            for name in ("Torso", "Belt", "Tail_Hair") + tuple("Fold_%d" % k for k in range(6)):
                l = self.find(name)
                for x, y in [p[:2] for p in l.points]:
                    if name == "Tail_Hair":
                        t = max(0.0, min(2.0, (x - self.x - 0.02) / 0.16))
                        share = {"Hair_A": max(0.0, 1 - t), "Hair_B": 1 - abs(1 - t), "Hair_C": max(0.0, t - 1)}
                    else:
                        t = max(0.0, min(1.0, (y + 0.42) / 0.34))
                        share = {"Hips": 1 - t, "Chest": t}
                    for bone, weight in share.items():
                        l.weight_paint((x, y), 1e-4, bone, weight=weight, normalize=False)
        else:
            self.on_bone("Body", "Chest")
            self.on_bone("Tail_Hair", "Hair_A")
        if self.penciled:
            must(ops.draw.preset_load(name="6B Pencil"))
        for k in range(self.plain):
            if k % 40 == 0:
                g = "Plain_%d" % (k // 40)
                self.group(g, "Extras")
                self.on_bone(g, ("Head", "Chest", "Hips", "Hand_L")[k // 40 % 4])
            at = (rng.uniform(-0.9, 0.9), rng.uniform(-0.6, 0.8))
            if k % 5 == 0 or self.penciled:
                self.strokes("Plain_Line_%d" % k, at, (0.05, 0.03), 4, g, 8, 0.006)
            else:
                self.blob("Plain_Shape_%d" % k, at, (0.03, 0.03), g, 24, width=0.006)
        self.constraints()
        self.actions(driven, shapes)
        if self.has("frames"):
            for k in range(3):
                layers.active = self.find("Extras")
                must(ops.layer.new_fbf_vector())
                layers.active.name = "Flick_%d%s" % (k, self.tag)
                for frame in (1, 5, 9):
                    self.doc.frame_current = frame
                    if frame > 1:
                        must(ops.fbf.drawing_new())
                    layers.active.add_curve([(self.x - 0.6 + 0.02 * i, 0.6 + 0.1 * k + 0.02 * math.sin(i + frame))
                                             for i in range(8)])
                self.doc.frame_current = 0

    def brushed(self):
        """Lines drawn with brushes, as a pen draws them. Last of all, for every figure: what is made after takes the brush."""
        if not self.has("brushes"):
            return
        for k, brush in enumerate(("Ink", "Pencil", "Marker", "Graphite Pencil", "6B Pencil")):
            for name, at in (("Drawn_%d" % k, (-0.20 + 0.09 * k, 0.47)), ("Crease_%d" % k, (0.0, -0.3 + 0.06 * k))):
                self.layer(name, "Hair_Front" if name.startswith("Drawn") else "Body")
                must(ops.draw.preset_load(name=brush), brush)
                oanim.wm.set_draw(line_width=0.012, weld=False, fill=False, trim=False)
                for row in range(2):
                    samples = ";".join("%r,%r,%r,%r" % (
                        self.x + at[0] + 0.07 * (i / 23 - 0.5) * 2, at[1] + 0.03 * math.sin(i * 0.3 + row) + 0.03 * row,
                        0.3 + 0.6 * math.sin(math.pi * i / 23), i * 0.008) for i in range(24))
                    must(ops.draw.stroke(samples=samples, pixel=2.0 / self.doc.height, live="0"), brush)


def build(rig, seed):
    must(ops.wm.read_homefile(confirmed="1"))
    doc = oanim.data.document
    doc.auto_key = True
    if hasattr(doc, "auto_freeze_keys"):
        doc.auto_freeze_keys = False
    rng = random.Random(seed)
    whole = rig in ("figure", "figures", "crowd", "pencils")
    parts = set(PARTS) if whole else set(rig.split("+")) - {"plain"}
    assert parts <= set(PARTS), parts - set(PARTS)
    if not whole:
        parts.add("actions")
    count = 3 if rig == "figures" else 1
    figures = []
    for k in range(count):
        f = Figure(rng, ".%d" % (k + 1), 1.9 * (k - (count - 1) / 2), parts,
                   {"crowd": 1700, "pencils": 120}.get(rig, 0), rig == "pencils")
        f.build()
        figures.append(f)
    for f in figures:
        f.brushed()
    # Posed a little on a few frames, so there is something to scrub.
    for f in figures:
        for frame, turn, knob in ((1, 0.0, (0.0, 0.0)), (20, 0.25, (14.0, 6.0)), (40, -0.2, (-10.0, 12.0))):
            doc.frame_current = frame
            f.rig.bone_set("Chest", angle=turn)
            f.rig.bone_set("Knob", knob=knob)
    doc.frame_current = 20
    layers.active = figures[-1].rig
    return figures


if __name__ == "__main__":
    build(os.environ.get("LAG_RIG", "figure"), int(os.environ.get("LAG_SEED", "1")))
    all_layers = layers.all()
    print("%s: %d layers, %d points, %d modifiers" % (
        os.environ.get("LAG_RIG", "figure"), len(all_layers), sum(l.point_count for l in all_layers if l.type == "VECTOR"),
        sum(len(l.modifiers) for l in all_layers)))
    must(ops.wm.save_as_mainfile(filepath=os.environ["LAG_OUT"]))
