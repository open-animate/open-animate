# What's new

Every version's changes, newest first. `tools/release_notes.py` makes each release's description from its part here.

Of a version such as 0.2.1, the middle number goes up with new features and the last one with fixes alone. "0.2.0 Beta 1" is
a test build of what 0.2.0 will be. 1.0.0 will be the first after the app's own beta.

## 0.2.0

- **Joint Patch** (Masking tab > Add Mask, or right-click the layers) draws overlapping layers as one shape, such as an
  upper and a lower arm or locks of hair, with a crease where they meet. The crease can show When Bent, Always, or join
  the layers only inside a patch shape you draw. Length and Side can be keyed, and several layers can be patched at once.
- **Clip to Layers** (Masking tab > Add Mask) clips a pattern to several layers or groups, wherever they are in the Layers
  list: click the first one, or several with Shift held. Each piece goes in front or behind with the layer it is on, as
  Draw Order moves it. Its card is a plain list of the layers, + to click more, and one Line setting for them all: Over
  their lines or Under them. A mask's menu turns it into a Clip to Layers, or back into a mask with every setting.
- **Add Mask** lists Clip to Below and Clip to Layers first, then Alpha Mask and Shape Mask (unstable), each a submenu.
- **Alpha Masks** by a vector layer have Mask With (Drawn, Fills or Strokes), Fill Every Shape and Grow, as Shape Masks do.
  Fills stops at the inner edge of the layer's lines, Drawn covers the lines too.
- No thin light rim any more where a mask cuts a layer away under the one drawn over it, such as an eye under an eyebrow.
- The drawing no longer stays as it was on some frames while scrubbing, where a masked or see-through group only changed the
  order its layers are drawn in.
- Several masking layers picked in a mask can be set together, such as Mask With or Line.
- **Head and Tail** on a layer's Parent Bone (Armature modifier, Deform: Curve) set how much of the bone by each end keeps
  the drawing's size when the bone stretches, so an arm can stretch without its shoulder or cuff stretching too. Deform's
  Points and Curve are one mode, Curve, which bends the drawing when its bone is bendy. What a layer follows can be
  changed on any frame now.
- **Inherit Scale** has **Squash & Stretch**: a bone set to it, and all that hangs from it, is squashed and stretched along with
  its parent, so a face's eyes stay on the head. Full stays the default, for arms and legs.
- A new **Armature modifier** starts on Follow: Bone, with the active bone or the nearest one, unless the drawing has weights
  already. Bone is on the left. Groups given a bone start on Deform: Curve, as drawings do.
- **Push Bone** on a Dynamics constraint swings a bone from another bone's movement: pick a head turn's controller, and the
  hair is thrown off as it slides, staying on the head. Push Position and Push Rotation set how strongly its moves and its
  turns are felt, and can be keyed.
- **Move Only Bones** keeps a drawing still when a Curve, Cage or Mesh Deform bends it too, on the drawing or on a group
  around it: its lines no longer kink, or bulge between its points.
- **Even Spacing** on a Curve Deform's Envelope method: the drawing follows only the curve's shape, so making a handle
  longer or shorter no longer slides it along the curve. On for new Curve Deforms; files you already have keep theirs off.
- **Pins show their scale**: a pin bone's circle stretches as it is scaled, Y the way its tick points and X across, and is
  clicked where it is drawn. At scale 1 it is its Pin Size, as before.
- **Symmetrize goes by groups**: Brow_L in Face_L makes or replaces Brow_R in Face_R, in the same place among its
  neighbours, rather than a layer beside it or one of that name somewhere else. A drawing never replaces a group, a copy
  left on the wrong side moves over when symmetrized again, and the menu says what it will replace. Mirror X finds the
  other side the same way.
- Symmetrizing an action bone mirrors its action right when two layers on a side share a name, and at the ends of open
  lines. One of the two could clear the other's keys, and end handles came out turned halfway.
- **The Motion Path tool** no longer turns Motion Paths on: its paths show while you use it and go when you leave it.
- A 2 Axis Controller that is only a slider has no motion path.
- Alt click on a slider's bar picks its bone layer on every frame, not only on frame 0.
- The version always shows at the status bar's right end.
- **Opening .fla files** brings in far more of what they hold: sound, text, gradients, picture fills, tints, blend modes,
  movie clips and every scene. Symbols that swap drawings are switch layers with their drawings to pick, and symbols that
  move, shape tweens, motion tweens and tints that change are keys. Files from the oldest versions open, and so do files
  that hung or would not open before. What has no match here, such as filters, video and scripts, is named when a file opens.
- **Fill Color and Line Color can be keyed**: the diamond beside each in the Shapes tab, then change it on another frame.
- **Saving over a file** that another window or program has changed since you opened it asks first.
- **Hundreds of fixes**, most of them to bones, pinned arms and legs, live copies, Mirror X, Symmetrize, masks, keys that loop
  and actions. Moving a layer into a group that is clipped to it no longer closes the app.

## 0.1.0

The first version of Open Animate: a free, open source 2D animation app for Windows, Linux and Mac. It is a beta, so keep
copies of your work, and please [report what goes wrong](https://github.com/open-animate/open-animate/issues).

- **Draw** with vector lines you can reshape at any time, or paint on raster layers. Brushes range from clean ink to
  pencil, chalk, charcoal and watercolor, and there are fills, erasers, masks and sculpting.
- **Animate** by keying anything, with motion paths, timing curves and onion skins, or draw frame by frame.
- **Rig** characters with bones that bend, inverse kinematics, actions driven by bones, switch layers and deformers.
- **Bring in** pictures, video and sound, and render to MP4 or a sequence of PNGs.
- **Draw on an iPad** over your own network, with the same brushes.
- **Extend it** with Python: every action in the app can be scripted.
