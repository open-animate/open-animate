"""Register your own operators with Open Animate."""

import _oanim

from . import types

_STATUSES = {"FINISHED", "CANCELLED", "PASS_THROUGH"}


def _setting(cls, name):
    """An operator's setting, by its name or the older one with bl_ before it, which scripts written so still use."""
    return getattr(cls, name, None) or getattr(cls, "bl_" + name, None)


def _flags(cls):
    """An operator is logged in the Info editor, and an undo step unless it says undo = False. One of the older names
    does what its bl_options say, and neither without them, as it did."""
    if not cls.idname:
        return sorted(getattr(cls, "bl_options", ()))
    return ["REGISTER", "UNDO"] if cls.undo else ["REGISTER"]


def register_class(cls):
    """Make a oanim.types.Operator subclass available as oanim.ops.<idname>."""
    if not (isinstance(cls, type) and issubclass(cls, types.Operator)):
        raise TypeError(f"register_class expects a oanim.types.Operator subclass, got {cls!r}")
    idname = _setting(cls, "idname")
    if not idname:
        raise ValueError(f"{cls.__name__} has no idname")

    poll = cls.poll if hasattr(cls, "poll") else None

    def execute(context):
        result = cls().execute(context)
        statuses = set(result) & _STATUSES if isinstance(result, (set, frozenset)) else set()
        if len(statuses) != 1:
            raise ValueError(f"{cls.__name__}.execute() must return {{'FINISHED'}} or {{'CANCELLED'}}, got {result!r}")
        return statuses.pop()

    description = _setting(cls, "description") or (cls.__doc__ or "").strip()
    _oanim.register_operator(idname, _setting(cls, "label") or cls.__name__, description,
                             _flags(cls), poll, execute)


def flip_name(name):
    """The other side's name: "arm_L" <-> "arm_R", "L_foot" <-> "R_foot", "L arm" <-> "R arm",
    "Eye_Lash_L 2" <-> "Eye_Lash_R 2", "hand.L.001" <-> "hand.R.001", "LeftArm" <-> "RightArm"; a name
    without a side comes back as it is. Bone Symmetrize, X mirror editing and Symmetrize's weights pair
    bones by it."""
    return _oanim.flip_name(str(name))


def unregister_class(cls):
    _oanim.unregister_operator(_setting(cls, "idname"))
