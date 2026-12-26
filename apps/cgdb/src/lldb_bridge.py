"""cgdb LLDB bridge.

Runs inside `lldb -b -o "script exec(open(<this file>).read())"` (no target) and
speaks newline-delimited JSON with the cgdb frontend over two named pipes whose
paths are passed in CGDB_PIPE_IN / CGDB_PIPE_OUT.  The debugged program's
stdout/stderr are redirected to CGDB_OUT_FILE so the frontend can show program
output without mixing it into the protocol.
"""
import json
import os
import sys

import lldb

OUT = os.fdopen(os.open(os.environ["CGDB_PIPE_OUT"], os.O_WRONLY), "wb", buffering=0)


def send(obj):
    """Write one JSON line to the frontend in small chunks.

    macOS FIFOs block a single >16 KiB write without waking a poll()ing
    reader, so large responses (registers, backtraces) must be chunked.
    """
    data = (json.dumps(obj) + "\n").encode("utf-8")
    for start in range(0, len(data), 2048):
        OUT.write(data[start:start + 2048])


# Signal readiness before opening the request pipe, which blocks until the
# frontend has seen the greeting and opened its write end.
send({"ready": True})
R = os.fdopen(os.open(os.environ["CGDB_PIPE_IN"], os.O_RDONLY), "r", buffering=1)

DBG = lldb.SBDebugger.Create()
DBG.SetAsync(False)
# Keep lldb's own chatter out of the protocol channel.
DBG.SetOutputFile(lldb.SBFile(os.open(os.devnull, os.O_WRONLY), "w", True))
DBG.SetErrorFile(lldb.SBFile(os.open(os.devnull, os.O_WRONLY), "w", True))

OUT_FILE = os.environ.get("CGDB_OUT_FILE", "")
TARGET = None
PROCESS = None
LAUNCH = {"program": None, "args": [], "cwd": None}
SELECTED_FRAME = 0
LAST_WATCH = {}

STOP_REASONS = {
    lldb.eStopReasonInvalid: "invalid",
    lldb.eStopReasonNone: "none",
    lldb.eStopReasonTrace: "step",
    lldb.eStopReasonBreakpoint: "breakpoint",
    lldb.eStopReasonWatchpoint: "watchpoint",
    lldb.eStopReasonSignal: "signal",
    lldb.eStopReasonException: "exception",
    lldb.eStopReasonExec: "exec",
    lldb.eStopReasonPlanComplete: "step",
    lldb.eStopReasonThreadExiting: "exit",
    lldb.eStopReasonInstrumentation: "instrumentation",
}


def hx(v):
    if v is None or v < 0:
        return "0x0"
    return "0x%x" % v


def frame_info(frame):
    if frame is None or not frame.IsValid():
        return None
    line_entry = frame.GetLineEntry()
    file_path = ""
    line = 0
    if line_entry.IsValid():
        file_path = line_entry.GetFileSpec().fullpath or ""
        line = line_entry.GetLine()
    return {
        "index": frame.GetFrameID(),
        "func": frame.GetFunctionName() or "??",
        "file": file_path,
        "line": line,
        "pc": hx(frame.GetPC()),
    }


def current_frame():
    if PROCESS is None or not PROCESS.IsValid():
        return None
    thread = PROCESS.GetSelectedThread()
    if not thread.IsValid():
        return None
    count = thread.GetNumFrames()
    if count == 0:
        return None
    idx = SELECTED_FRAME if 0 <= SELECTED_FRAME < count else 0
    return thread.GetFrameAtIndex(idx)


def state_info():
    info = {"state": "none", "reason": "none", "exit_code": 0, "thread": 0,
            "threads": 0, "frame": None}
    if PROCESS is None or not PROCESS.IsValid():
        return info
    states = {
        lldb.eStateInvalid: "none",
        lldb.eStateUnloaded: "none",
        lldb.eStateConnected: "none",
        lldb.eStateAttaching: "none",
        lldb.eStateLaunching: "none",
        lldb.eStateStopped: "stopped",
        lldb.eStateRunning: "running",
        lldb.eStateStepping: "running",
        lldb.eStateCrashed: "crashed",
        lldb.eStateDetached: "exited",
        lldb.eStateExited: "exited",
        lldb.eStateSuspended: "stopped",
    }
    state = PROCESS.GetState()
    info["state"] = states.get(state, "none")
    info["threads"] = PROCESS.GetNumThreads()
    if state == lldb.eStateExited:
        info["reason"] = "exited"
        info["exit_code"] = PROCESS.GetExitStatus()
        return info
    if state == lldb.eStateCrashed:
        info["reason"] = "signal"
        return info
    thread = PROCESS.GetSelectedThread()
    if thread.IsValid():
        info["thread"] = thread.GetIndexID()
        reason = thread.GetStopReason()
        info["reason"] = STOP_REASONS.get(reason, "none")
        if reason == lldb.eStopReasonBreakpoint and thread.GetStopReasonDataCount() > 0:
            info["bp_id"] = thread.GetStopReasonDataAtIndex(0)
        elif reason == lldb.eStopReasonWatchpoint and thread.GetStopReasonDataCount() > 0:
            info["bp_id"] = thread.GetStopReasonDataAtIndex(0)
        info["frame"] = frame_info(current_frame())
    return info


def describe_bp(bp):
    locations = []
    total = bp.GetNumLocations()
    for i in range(total):
        addr = bp.GetLocationAtIndex(i).GetAddress()
        line_entry = addr.GetLineEntry()
        if not line_entry.IsValid():
            continue
        locations.append({
            "addr": hx(addr.GetLoadAddress(TARGET)) if addr.IsValid() else "",
            "file": line_entry.GetFileSpec().fullpath or "",
            "line": line_entry.GetLine(),
            "func": addr.GetFunction().GetName() if addr.GetFunction().IsValid() else "",
        })
    return {
        "id": bp.GetID(),
        "enabled": bp.IsEnabled(),
        "one_shot": bp.IsOneShot(),
        "hits": bp.GetHitCount(),
        "location_count": len(locations),
        "locations": locations,
    }


def all_bps():
    return [describe_bp(TARGET.GetBreakpointAtIndex(i))
            for i in range(TARGET.GetNumBreakpoints())]


def do_launch():
    global PROCESS, SELECTED_FRAME
    if TARGET is None:
        raise RuntimeError("no program loaded")
    if PROCESS is not None and PROCESS.IsValid() and PROCESS.GetState() in (
        lldb.eStateStopped, lldb.eStateRunning, lldb.eStateStepping, lldb.eStateSuspended
    ):
        PROCESS.Kill()
    SELECTED_FRAME = 0
    # SBLaunchInfo takes the arguments after argv[0]; lldb fills in argv[0]
    # from the target executable.
    args = list(LAUNCH["args"])
    info = lldb.SBLaunchInfo(args)
    if LAUNCH.get("cwd"):
        info.SetWorkingDirectory(LAUNCH["cwd"])
    if OUT_FILE:
        info.AddOpenFileAction(1, OUT_FILE, False, True)
        info.AddOpenFileAction(2, OUT_FILE, False, True)
    info.AddOpenFileAction(0, os.devnull, True, False)
    err = lldb.SBError()
    PROCESS = TARGET.Launch(info, err)
    if not PROCESS.IsValid() or err.Fail():
        raise RuntimeError("launch failed: %s" % (err.GetCString() or "unknown error"))
    return state_info()


def do_break(spec, one_shot=False):
    if TARGET is None:
        raise RuntimeError("no program loaded")
    spec = spec.strip()
    if not spec:
        raise RuntimeError("usage: break <function|file:line|*address>")
    bp = None
    if spec.startswith("*"):
        try:
            addr = int(spec[1:], 0)
        except ValueError:
            raise RuntimeError("bad address: %s" % spec)
        bp = TARGET.BreakpointCreateByAddress(addr)
    elif ":" in spec:
        path, line_text = spec.rsplit(":", 1)
        try:
            line = int(line_text)
        except ValueError:
            raise RuntimeError("bad line number in %s" % spec)
        if line <= 0:
            raise RuntimeError("line number must be positive")
        bp = TARGET.BreakpointCreateByLocation(path, line)
    else:
        bp = TARGET.BreakpointCreateByName(spec)
    if bp is None or not bp.IsValid():
        raise RuntimeError("could not create breakpoint at %s" % spec)
    if one_shot:
        bp.SetOneShot(True)
    result = describe_bp(bp)
    result["spec"] = spec
    return result


def require_process():
    if PROCESS is None or not PROCESS.IsValid():
        raise RuntimeError("no process (run the program first)")
    return PROCESS


def require_stopped():
    proc = require_process()
    state = proc.GetState()
    if state == lldb.eStateExited:
        raise RuntimeError("program has exited")
    if state != lldb.eStateStopped:
        raise RuntimeError("process is not stopped")
    return proc


def do_step(which):
    proc = require_stopped()
    thread = proc.GetSelectedThread()
    if not thread.IsValid():
        raise RuntimeError("no selected thread")
    if which == "next":
        thread.StepOver()
    elif which == "step":
        thread.StepInto()
    else:
        thread.StepOut()
    return state_info()


def resolve_address(expr):
    expr = (expr or "").strip()
    if not expr:
        raise RuntimeError("usage: memory <address|&variable> [count] [bytes|words|qwords]")
    if expr.startswith("0x") or expr.startswith("0X"):
        try:
            return int(expr, 16)
        except ValueError:
            raise RuntimeError("bad address: %s" % expr)
    frame = current_frame()
    if frame is None:
        raise RuntimeError("no frame to evaluate '%s' in" % expr)
    value = frame.EvaluateExpression(expr)
    err = value.GetError()
    if err.Fail():
        raise RuntimeError(err.GetCString() or "cannot evaluate address expression")
    addr = value.GetValueAsUnsigned(0)
    if addr == 0:
        raise RuntimeError("expression '%s' evaluates to a null address" % expr)
    return addr


def handle(cmd):
    global SELECTED_FRAME, LAUNCH, TARGET, PROCESS
    op = cmd.get("cmd")
    if op == "init":
        program = cmd.get("program")
        if not program or not os.path.exists(program):
            raise RuntimeError("program not found: %s" % program)
        LAUNCH = {"program": program, "args": cmd.get("args") or [],
                  "cwd": cmd.get("cwd") or None}
        TARGET = DBG.CreateTarget(program)
        if not TARGET.IsValid():
            raise RuntimeError("cannot create debug target: %s" % program)
        return {"program": program, "triple": TARGET.GetTriple()}
    if op == "break":
        return do_break(cmd.get("target", ""), bool(cmd.get("one_shot")))
    if op == "delete":
        if TARGET is None:
            raise RuntimeError("no program loaded")
        if cmd.get("all"):
            TARGET.DeleteAllBreakpoints()
            return {"deleted": "all"}
        bp_id = int(cmd.get("bp", 0))
        if not TARGET.BreakpointDelete(bp_id):
            raise RuntimeError("no breakpoint %d" % bp_id)
        return {"deleted": bp_id}
    if op == "enable":
        if TARGET is None:
            raise RuntimeError("no program loaded")
        bp_id = int(cmd.get("bp", 0))
        bp = TARGET.FindBreakpointByID(bp_id)
        if not bp.IsValid():
            raise RuntimeError("no breakpoint %d" % bp_id)
        bp.SetEnabled(bool(cmd.get("on", True)))
        return describe_bp(bp)
    if op == "breakpoints":
        if TARGET is None:
            raise RuntimeError("no program loaded")
        return {"breakpoints": all_bps()}
    if op == "run":
        return do_launch()
    if op == "continue":
        proc = require_stopped()
        proc.Continue()
        return state_info()
    if op in ("next", "step", "finish"):
        return do_step(op)
    if op == "kill":
        if PROCESS is not None and PROCESS.IsValid():
            PROCESS.Kill()
        return state_info()
    if op in ("locals", "args"):
        frame = current_frame()
        if frame is None:
            raise RuntimeError("no frame (run the program and stop it first)")
        variables = frame.GetVariables(True, op == "locals", False, True)
        out = []
        for var in variables:
            out.append({
                "name": var.GetName(),
                "type": var.GetTypeName() or "",
                "value": var.GetValue() or "",
                "summary": var.GetSummary() or "",
            })
        return {"variables": out}
    if op in ("print", "set"):
        frame = current_frame()
        if frame is None:
            raise RuntimeError("no frame (run the program and stop it first)")
        expr = (cmd.get("expr") or "").strip()
        if not expr:
            raise RuntimeError("usage: %s <expression>" % op)
        if op == "set" and "=" not in expr:
            raise RuntimeError("usage: set <variable> = <expression>")
        value = frame.EvaluateExpression(expr)
        err = value.GetError()
        if err.Fail():
            raise RuntimeError(err.GetCString() or "cannot evaluate expression")
        return {"name": value.GetName() or "", "type": value.GetTypeName() or "",
                "value": value.GetValue() or "", "summary": value.GetSummary() or ""}
    if op == "backtrace":
        proc = require_process()
        thread = proc.GetSelectedThread()
        if not thread.IsValid():
            raise RuntimeError("no selected thread")
        frames = []
        for i in range(thread.GetNumFrames()):
            info = frame_info(thread.GetFrameAtIndex(i))
            info["index"] = i
            frames.append(info)
        return {"frames": frames, "selected": SELECTED_FRAME}
    if op == "frame":
        proc = require_process()
        thread = proc.GetSelectedThread()
        index = int(cmd.get("index", 0))
        if index < 0 or index >= thread.GetNumFrames():
            raise RuntimeError("no frame %d (have %d)" % (index, thread.GetNumFrames()))
        SELECTED_FRAME = index
        return {"frame": frame_info(thread.GetFrameAtIndex(index))}
    if op == "registers":
        frame = current_frame()
        if frame is None:
            raise RuntimeError("no frame (run the program and stop it first)")
        regs = []
        for reg_set in frame.GetRegisters():
            set_name = reg_set.GetName() or ""
            for reg in reg_set:
                regs.append({"set": set_name, "name": reg.GetName(),
                             "value": reg.GetValue() or "",
                             "type": reg.GetTypeName() or ""})
        return {"registers": regs}
    if op == "register":
        frame = current_frame()
        if frame is None:
            raise RuntimeError("no frame (run the program and stop it first)")
        name = (cmd.get("name") or "").strip()
        if not name:
            raise RuntimeError("usage: register <name>")
        reg = frame.FindRegister(name)
        if not reg.IsValid():
            raise RuntimeError("no register %s" % name)
        return {"name": name, "value": reg.GetValue() or "",
                "type": reg.GetTypeName() or ""}
    if op == "memory":
        proc = require_process()
        address = resolve_address(cmd.get("addr", ""))
        unit = cmd.get("unit", "bytes")
        try:
            count = int(cmd.get("count", 64))
        except (TypeError, ValueError):
            raise RuntimeError("bad count: %s" % cmd.get("count"))
        if unit == "words":
            size = count * 4
        elif unit == "qwords":
            size = count * 8
        elif unit == "bytes":
            size = count
        else:
            raise RuntimeError("bad unit: %s (use bytes, words or qwords)" % unit)
        if size <= 0 or size > 4096:
            raise RuntimeError("memory size out of range (1-4096 bytes)")
        err = lldb.SBError()
        data = proc.ReadMemory(address, size, err)
        if data is None or err.Fail():
            raise RuntimeError("cannot read memory at %s: %s" %
                               (hx(address), err.GetCString() or "read failed"))
        return {"addr": hx(address), "size": size, "unit": unit, "count": count,
                "hex": data.hex()}
    if op == "threads":
        proc = require_process()
        out = []
        for i in range(proc.GetNumThreads()):
            thread = proc.GetThreadAtIndex(i)
            info = frame_info(thread.GetFrameAtIndex(0)) if thread.GetNumFrames() > 0 else None
            out.append({"index": thread.GetIndexID(), "id": thread.GetThreadID(),
                        "name": thread.GetName() or "", "frame": info})
        return {"threads": out}
    if op == "disassemble":
        if TARGET is None:
            raise RuntimeError("no program loaded")
        name = (cmd.get("func") or "").strip()
        if name:
            contexts = TARGET.FindFunctions(name)
            if contexts.GetSize() == 0:
                raise RuntimeError("no function %s" % name)
            symbol = contexts.GetContextAtIndex(0).GetSymbol()
            start = symbol.GetStartAddress()
            if not start.IsValid():
                raise RuntimeError("function %s has no address" % name)
            base = start.GetLoadAddress(TARGET)
            if base == lldb.LLDB_INVALID_ADDRESS:
                raise RuntimeError("function %s is not loaded" % name)
            count = int(cmd.get("count", 48))
            insn_list = TARGET.ReadInstructions(lldb.SBAddress(base, TARGET), count)
        else:
            frame = current_frame()
            if frame is None:
                raise RuntimeError("no frame (run the program and stop it first)")
            insn_list = frame.GetFunction().GetInstructions(TARGET)
        instructions = []
        for i in range(insn_list.GetSize()):
            insn = insn_list.GetInstructionAtIndex(i)
            instructions.append({
                "addr": hx(insn.GetAddress().GetLoadAddress(TARGET)),
                "mnemonic": insn.GetMnemonic(TARGET),
                "operands": insn.GetOperands(TARGET),
            })
        return {"instructions": instructions}
    if op == "lookup":
        if TARGET is None:
            raise RuntimeError("no program loaded")
        name = (cmd.get("symbol") or "main").strip()
        contexts = TARGET.FindFunctions(name)
        if contexts.GetSize() == 0:
            raise RuntimeError("no symbol %s" % name)
        start = contexts.GetContextAtIndex(0).GetSymbol().GetStartAddress()
        line_entry = start.GetLineEntry()
        return {
            "func": name,
            "file": line_entry.GetFileSpec().fullpath or "" if line_entry.IsValid() else "",
            "line": line_entry.GetLine() if line_entry.IsValid() else 0,
            "addr": hx(start.GetLoadAddress(TARGET)),
        }
    if op == "quit":
        if PROCESS is not None and PROCESS.IsValid():
            try:
                PROCESS.Kill()
            except Exception:
                pass
        return {"bye": True}
    raise RuntimeError("unknown command: %s" % op)


def main():
    while True:
        line = R.readline()
        if not line:
            break
        line = line.strip()
        if not line:
            continue
        request_id = None
        try:
            command = json.loads(line)
            request_id = command.get("id")
            data = handle(command)
            response = {"id": request_id, "ok": True, "data": data, "stop": state_info()}
        except Exception as exc:  # noqa: BLE001 - report every failure to the frontend
            response = {"id": request_id, "ok": False, "error": str(exc), "stop": state_info()}
        try:
            send(response)
        except BrokenPipeError:
            break
        if response.get("ok") and isinstance(response.get("data"), dict) \
                and response["data"].get("bye"):
            break


main()
