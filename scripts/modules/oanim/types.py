"""The base class for an operator of your own."""


class Operator:
    """Base class for your own operators.

    Subclasses set idname ("category.name") and label, and define
    execute(self, context), returning {'FINISHED'} or {'CANCELLED'}.
    An optional poll(cls, context) classmethod decides when the operator is available.
    Running one is one undo step; one that changes nothing in the file sets undo = False.
    """

    # The name Python runs it by, "category.name": oanim.ops.category.name().
    idname = ""
    # Its name in the app.
    label = ""
    # What it does, for its tooltip (without one, the class's docstring).
    description = ""
    # Whether running it is an undo step.
    undo = True

    def execute(self, context):
        raise NotImplementedError(f"{type(self).__name__}.execute() is not defined")
