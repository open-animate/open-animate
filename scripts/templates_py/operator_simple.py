import oanim


class SimpleOperator(oanim.types.Operator):
    """Tooltip"""
    idname = "doc.simple_operator"
    label = "Simple Operator"
    undo = False  # It changes nothing in the file

    @classmethod
    def poll(cls, context):
        return context.document is not None

    def execute(self, context):
        print("Hello from", context.document.name)
        return {'FINISHED'}


def register():
    oanim.utils.register_class(SimpleOperator)


def unregister():
    oanim.utils.unregister_class(SimpleOperator)


if __name__ == "__main__":
    register()

    # test call
    oanim.ops.doc.simple_operator()
