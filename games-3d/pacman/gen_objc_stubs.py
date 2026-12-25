#!/usr/bin/env python3
"""Generate argument-safe Objective-C class-message stubs for the sokol link.

Clang's selector-stub ABI refers to symbols of the form

    objc_msgSendClass$<selector>$_OBJC_CLASS_$_<Class>

When the ObjC object is linked outside an ObjC toolchain invocation, the
linker does not synthesise these stubs, so they are provided here.

Each stub must preserve every argument register (x2..x7): it may only load
the receiver and selector into x0/x1 and tail-branch to objc_msgSend.  The
class pointer and registered selector are therefore resolved once at load
time by a constructor and stored in data slots; the stub body itself makes
no calls.

Usage:
    nm -u sokol.o | python3 gen_objc_stubs.py > objc_stubs.s
"""

import sys


def main() -> int:
    names = []
    for line in sys.stdin:
        name = line.strip()
        if name.startswith("_objc_msgSendClass$") and name not in names:
            names.append(name)

    text = [".text"]
    data = []
    strings = []
    constructors = []

    for index, symbol in enumerate(names):
        body = symbol[len("_objc_msgSendClass$"):]
        selector, class_name = body.split("$_OBJC_CLASS_$_", 1)

        class_slot = "L_class_%d" % index
        selector_slot = "L_selector_%d" % index
        class_string = "L_class_string_%d" % index
        selector_string = "L_selector_string_%d" % index

        data += [".p2align 3", "%s:" % class_slot, "    .quad 0",
                 "%s:" % selector_slot, "    .quad 0"]
        strings += [(class_string, class_name), (selector_string, selector)]
        constructors.append((index, class_slot, selector_slot,
                             class_string, selector_string))

        # x9 is scratch: it is not an argument register, so x2..x7 survive.
        text += [
            '.globl "%s"' % symbol,
            ".p2align 2",
            '"%s":' % symbol,
            "    adrp x9, %s@PAGE" % class_slot,
            "    ldr  x0, [x9, %s@PAGEOFF]" % class_slot,
            "    adrp x9, %s@PAGE" % selector_slot,
            "    ldr  x1, [x9, %s@PAGEOFF]" % selector_slot,
            "    b    _objc_msgSend",
            "",
        ]

    for (index, class_slot, selector_slot, class_string,
         selector_string) in constructors:
        text += [
            "L_constructor_%d:" % index,
            "    stp x29, x30, [sp, #-16]!",
            "    adrp x0, %s@PAGE" % class_string,
            "    add  x0, x0, %s@PAGEOFF" % class_string,
            "    bl   _objc_getClass",
            "    adrp x8, %s@PAGE" % class_slot,
            "    str  x0, [x8, %s@PAGEOFF]" % class_slot,
            "    adrp x0, %s@PAGE" % selector_string,
            "    add  x0, x0, %s@PAGEOFF" % selector_string,
            "    bl   _sel_registerName",
            "    adrp x8, %s@PAGE" % selector_slot,
            "    str  x0, [x8, %s@PAGEOFF]" % selector_slot,
            "    ldp x29, x30, [sp], #16",
            "    ret",
            "",
        ]

    if data:
        text.append(".section __DATA,__data")
        text += data
        text.append(".section __TEXT,__cstring,cstring_literals")
        for label, value in strings:
            escaped = value.replace("\\", "\\\\").replace('"', '\\"')
            text += ["%s:" % label, '    .asciz "%s"' % escaped]
        text.append(".section __DATA,__mod_init_func,mod_init_funcs")
        for (index, *_rest) in constructors:
            text.append(".quad L_constructor_%d" % index)

    sys.stdout.write("\n".join(text) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
