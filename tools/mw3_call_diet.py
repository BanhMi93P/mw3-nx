#!/usr/bin/env python3
"""Port of BO2's tools/call_diet.py adapted for mw3-nx (SP app/generated and MP app/generated_mp).

Line-for-line post-codegen pass:
  --lr      `ctx.lr = 0x...;` before direct unhooked calls / REX_INL / __save* / __rest*
            becomes `REX_LR_SKIP(0x...);` where no host hook, mflr_data, indirect tail call,
            or mflr_after_call can observe it.
  --nonarg  Localizes volatile non-argument registers (r0, r2, r11, r12, f0) as C++ locals in
            functions that do not read them at entry or after kept calls, inserting REX_NA_OUT /
            REX_NA_IN around calls to keep-list functions, REX_INL, REX_CALL_INDIRECT_FUNC,
            ppc_setjmp, and __save*/__rest* (for r12).
  --audit   Prints analysis counts and exits without modifying generated files.
"""
import argparse
import glob
import os
import re
import sys
from collections import defaultdict

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hook_bypass_check  # noqa: E402
import direct_calls  # noqa: E402

REGS = ("r0", "r2", "r11", "r12", "f0")
ALL = (1 << len(REGS)) - 1
BIT = {r: 1 << i for i, r in enumerate(REGS)}
STAMP = ".mw3_call_diet"

FN = re.compile(r"^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\) \{$")
LABEL = re.compile(r"^(loc_[0-9A-F]+):$")
IF_GOTO = re.compile(r"^if \((.*)\) goto (loc_[0-9A-F]+);$")
IF_RET = re.compile(r"^if \((.*)\) return;$")
IF_STMT = re.compile(r"^if \((.*)\) (.+;)$")
GOTO = re.compile(r"^goto (loc_[0-9A-F]+);$")
SWITCH = re.compile(r"^switch \((.*)\) \{$")
DIRECT = re.compile(r"(?<![\w])(__imp__)?(sub_[0-9A-F]{8})\(ctx, base\);")
INL_CALL = re.compile(r"REX_INL\((sub_[0-9A-F]{8})\)\(ctx, base\);")
SAV_REST = re.compile(r"(?<![\w])(__save\w+|__rest\w+)\(ctx, base\);")
NORETURN_IMPORT = re.compile(
    r"(?<![\w])__imp__(ExTerminateThread|KeBugCheck|KeBugCheckEx|HalReturnToFirmware|"
    r"XamLoaderTerminateTitle|XamLoaderLaunchTitle)\(ctx, base\);"
)
HOSTCALL = re.compile(r"(?<![\w])(__imp__\w+|rexcrt_\w+)\(ctx, base\);")
INDIRECT = re.compile(r"REX_CALL_INDIRECT_FUNC\([^;]*\);")
SETJMP_CALL = re.compile(r"(?<![\w])ppc_setjmp\([^;]*\);")
USE_ANY = re.compile(r"(?<![\w.])(?:ctx\.|ll_)(r0|r2|r11|r12|f0)(?![\w])")
CTX_NONARG = re.compile(r"(?<![\w.])ctx\.(r0|r2|r11|r12|f0)(?![\w])")
FULLWRITE = re.compile(r"^(?:ctx\.|ll_)(r0|r2|r11|r12|f0)\.(u64|s64|f64) = ")
ANYWRITE = re.compile(r"^(?:ctx\.|ll_)(r0|r2|r11|r12|f0)\.\w+ = ")
FP_SIGN = re.compile(r"^REX_(?:FNEG|FABS|FNABS)\((?:ctx\.|ll_)(f0),\s*(.+)\);$")
LR_READ = re.compile(r"^REX_LR_READ\((?:ctx\.|ll_)(r\d+)\);$")
DEAD_REC = re.compile(r"^REX_DEAD_REC\([^,]+,\s*[^,]+,\s*(.+),\s*cr0\.")
LRSET = re.compile(r"^(\t+)ctx\.lr = (0x[0-9A-F]+);$")
MFLR = re.compile(r"^(?:(?:ctx\.|ll_)?(r\d+|f\d+)\.u64 = ctx\.lr;|REX_LR_READ\((?:ctx\.|ll_)?(r\d+)\);)$")
SELF_CANCEL = re.compile(
    r"\(~(?:ctx\.|ll_)(?P<a>r0|r2|r11|r12|f0)\.(?P<b>\w+) \+ (?:ctx\.|ll_)(?P=a)\.(?P=b) < "
    r"~(?:ctx\.|ll_)(?P=a)\.(?P=b)\)|"
    r"~(?:ctx\.|ll_)(r0|r2|r11|r12|f0)\.(\w+) \+ (?:ctx\.|ll_)\3\.\4|"
    r"(?:ctx\.|ll_)(r0|r2|r11|r12|f0)\.(\w+) \^ (?:ctx\.|ll_)\5\.\6"
)


class Fn:
    __slots__ = (
        "name",
        "path",
        "start",
        "end",
        "stmts",
        "succ",
        "writes",
        "indirect",
        "calls",
        "tail",
        "indirect_tail",
        "mflr_data",
        "mflr_after_call",
    )


def reads_of(text):
    if "ctx." not in text and "ll_" not in text:
        return 0
    if "~" in text or " ^ " in text:
        text = SELF_CANCEL.sub("0", text)
    m = 0
    for r in USE_ANY.findall(text):
        m |= BIT[r]
    return m


def parse_file(path):
    lines = open(path, encoding="utf-8").read().split("\n")
    fns = []
    i = 0
    n = len(lines)
    while i < n:
        ln = lines[i]
        if ln.startswith("DEFINE_REX_FUNC(sub_"):
            m = FN.match(ln)
            if m:
                f = Fn()
                f.name, f.path, f.start = m.group(1), path, i
                j = i + 1
                while j < n and lines[j] != "}":
                    j += 1
                f.end = j
                fns.append(f)
                i = j + 1
                continue
        i += 1
    return lines, fns


def load(gen):
    files = sorted(os.path.join(gen, x) for x in os.listdir(gen) if re.fullmatch(r"\w+_recomp\.\d+\.cpp", x))
    data = {}
    fns = {}
    for p in files:
        lines, fl = parse_file(p)
        data[p] = (lines, fl)
        for f in fl:
            fns[f.name] = f
    return data, fns


def parse_fn(f, lines, inl_targets):
    stmts = []
    labels = {}
    pending_sw = None
    writes = 0
    for li in range(f.start + 1, f.end):
        s = lines[li].strip()
        if not s or s[0] == "/":
            continue
        if s.startswith(
            ("REX_FUNC_PROLOGUE", "REX_R1_LOCAL", "REX_LOOP_LOCAL", "REX_LOOP_IN", "REX_LOOP_OUT",
             "REX_LEAF_LOCAL", "REX_CARD_")
        ) or s == "uint32_t ea{};":
            continue
        if s == "return;":
            stmts.append((li, 0, 0, "return", None))
            continue
        if s.startswith("PPC") and s.endswith("{};"):
            continue
        if s[-1] == ":" and s.startswith("loc_"):
            labels[s[:-1]] = len(stmts)
            stmts.append((li, 0, 0, "label", None))
            continue
        if pending_sw is not None:
            sw = stmts[pending_sw]
            if s == "}":
                pending_sw = None
                continue
            if s.startswith("goto loc_"):
                sw[4][0].append(s[5:-1])
            elif s == "default:":
                sw[4][1] = True
            continue
        if s.startswith("switch ("):
            pending_sw = len(stmts)
            stmts.append([li, reads_of(s), 0, "switch", [[], False]])
            continue
        if s.startswith("if ("):
            mg = IF_GOTO.match(s)
            if mg:
                stmts.append((li, reads_of(mg.group(1)), 0, "ifgoto", mg.group(2)))
                continue
            mr = IF_RET.match(s)
            if mr:
                stmts.append((li, reads_of(mr.group(1)), 0, "ifret", None))
                continue
        if s.startswith("goto loc_"):
            stmts.append((li, 0, 0, "goto", s[5:-1]))
            continue
        if s.startswith(("__builtin_trap()", "ppc_longjmp(")) or (
            "__imp__" in s and NORETURN_IMPORT.search(s)
        ):
            stmts.append((li, reads_of(s), 0, "stop", None))
            continue
        if "REX_INL(" in s:
            mi = INL_CALL.search(s)
            if mi:
                inl_targets.add(mi.group(1))
                stmts.append((li, reads_of(s), 0, "call", ("direct", mi.group(1))))
                continue
        if "__save" in s or "__rest" in s:
            msv = SAV_REST.search(s)
            if msv:
                is_save = msv.group(1).startswith("__save")
                if not is_save:
                    writes |= BIT["r12"]
                stmts.append((li, reads_of(s) | (BIT["r12"] if is_save else 0), 0, "call", ("saverest", is_save)))
                continue
        if "(ctx, base);" in s:
            md = DIRECT.search(s)
            if md:
                stmts.append((li, reads_of(s), 0, "call", ("direct", md.group(2))))
                continue
            if HOSTCALL.search(s):
                stmts.append((li, reads_of(s), 0, "call", ("host", None)))
                continue
        if "REX_CALL_INDIRECT_FUNC(" in s:
            stmts.append((li, reads_of(s), 0, "call", ("indirect", None)))
            continue
        if "ppc_setjmp(" in s or "ctx = env" in s or "= ctx;" in s:
            stmts.append((li, reads_of(s), 0, "call", ("host", None)))
            continue
        mf = FP_SIGN.match(s)
        if mf:
            writes |= BIT[mf.group(1)]
            stmts.append((li, reads_of(mf.group(2)), BIT[mf.group(1)], "stmt", None))
            continue
        mlr = LR_READ.match(s)
        if mlr:
            if mlr.group(1) in BIT:
                writes |= BIT[mlr.group(1)]
                stmts.append((li, 0, BIT[mlr.group(1)], "stmt", None))
            else:
                stmts.append((li, 0, 0, "stmt", None))
            continue
        if s.startswith("REX_DEAD_DEF("):
            stmts.append((li, 0, 0, "stmt", None))
            continue
        if s.startswith("REX_DEAD_REC("):
            dr = DEAD_REC.match(s)
            stmts.append((li, reads_of(dr.group(1)) if dr else reads_of(s), 0, "stmt", None))
            continue
        cond = IF_STMT.match(s) if s.startswith("if (") else None
        body = cond.group(2) if cond else s
        r = reads_of(cond.group(1)) if cond else 0
        w = FULLWRITE.match(body)
        if w:
            r |= reads_of(body[w.end() :])
            k = 0 if cond else BIT[w.group(1)]
            writes |= BIT[w.group(1)]
        else:
            aw = ANYWRITE.match(body)
            if aw:
                writes |= BIT[aw.group(1)]
            r |= reads_of(body)
            k = 0
        stmts.append((li, r, k, "stmt", None))

    n = len(stmts)
    succ = []
    for idx, st in enumerate(stmts):
        kind = st[3]
        nxt = [idx + 1] if idx + 1 < n else []
        if kind == "goto":
            succ.append([labels[st[4]]] if st[4] in labels else [])
        elif kind == "ifgoto":
            succ.append(nxt + ([labels[st[4]]] if st[4] in labels else []))
        elif kind in ("return", "stop"):
            succ.append([])
        elif kind == "switch":
            t = [labels[x] for x in st[4][0] if x in labels]
            succ.append(t + ([] if st[4][1] else nxt))
        else:
            succ.append(nxt)
    f.stmts = stmts
    f.succ = succ
    f.writes = writes
    f.calls = sorted({st[4][1] for st in stmts if st[3] == "call" and st[4][0] == "direct"})
    f.indirect = any(st[3] == "call" and st[4][0] == "indirect" for st in stmts)


def audit_nonarg(data, fns, extra_keep):
    inl_targets = set()
    callers_of = defaultdict(list)
    for _, (lines, fl) in data.items():
        for f in fl:
            parse_fn(f, lines, inl_targets)
            for c in f.calls:
                callers_of[c].append(f.name)

    keep = set(extra_keep) | inl_targets
    mod = {n: (ALL if f.indirect else f.writes) for n, f in fns.items()}
    q = list(fns.keys())
    inq = set(q)
    while q:
        n = q.pop()
        inq.discard(n)
        for p in callers_of[n]:
            m2 = mod[p] | mod[n]
            if m2 != mod[p]:
                mod[p] = m2
                if p not in inq:
                    inq.add(p)
                    q.append(p)

    entry = {n: 0 for n in fns}
    exitc = {n: 0 for n in fns}
    need = defaultdict(int)
    dirty = set(fns.keys())
    unfixable = set()
    while dirty:
        batch = list(dirty)
        dirty.clear()
        for n in batch:
            f = fns[n]
            stmts, succ = f.stmts, f.succ
            cnt = len(stmts)
            if not cnt:
                continue
            inE = [0] * cnt
            inC = [0] * cnt
            inE[0] = ALL
            eff = {}
            for idx, st in enumerate(stmts):
                if st[3] == "call":
                    kind, tgt = st[4]
                    if kind == "direct":
                        if tgt in keep:
                            eff[idx] = (st[1] | entry.get(tgt, ALL), exitc.get(tgt, 0))
                        else:
                            eff[idx] = (st[1], mod.get(tgt, ALL))
                    elif kind == "indirect":
                        eff[idx] = (st[1], ALL)
                    else:
                        eff[idx] = (st[1], 0)
            work = list(range(cnt - 1, -1, -1))
            on = [True] * cnt
            while work:
                idx = work.pop()
                on[idx] = False
                st = stmts[idx]
                e, c = inE[idx], inC[idx]
                if st[3] == "call":
                    oe, oc = e, c | eff[idx][1]
                else:
                    oe, oc = e & ~st[2], c & ~st[2]
                for jj in succ[idx]:
                    ne, nc = inE[jj] | oe, inC[jj] | oc
                    if ne != inE[jj] or nc != inC[jj]:
                        inE[jj], inC[jj] = ne, nc
                        if not on[jj]:
                            on[jj] = True
                            work.append(jj)
            ent = 0
            ex = 0
            nd = need.get(n, 0)
            pred = None
            for idx, st in enumerate(stmts):
                r = eff[idx][0] if st[3] == "call" else st[1]
                ent |= r & inE[idx]
                if st[3] in ("return", "ifret"):
                    ex |= inC[idx]
                    r |= nd
                if r & inC[idx]:
                    if pred is None:
                        pred = [[] for _ in range(cnt)]
                        for a, ss in enumerate(succ):
                            for b in ss:
                                pred[b].append(a)
                    seen = set()
                    wk = [(pp, r & inC[idx]) for pp in pred[idx]]
                    while wk:
                        jj, bb = wk.pop()
                        if (jj, bb) in seen:
                            continue
                        seen.add((jj, bb))
                        st2 = stmts[jj]
                        if st2[3] == "call":
                            k2, t2 = st2[4]
                            if k2 == "indirect":
                                unfixable.add((n, st[0], st[3], bb))
                            elif k2 == "direct":
                                e2 = exitc.get(t2, 0) if t2 in keep else mod.get(t2, ALL)
                                if e2 & bb:
                                    if t2 not in keep:
                                        keep.add(t2)
                                        dirty.add(t2)
                                        for cc in callers_of[t2]:
                                            dirty.add(cc)
                                    elif (need[t2] | (e2 & bb)) != need[t2]:
                                        need[t2] |= e2 & bb
                                        dirty.add(t2)
                        b2 = bb & ~st2[2] if st2[3] != "call" else bb
                        if b2:
                            for pp in pred[jj]:
                                wk.append((pp, b2))
            if stmts[-1][3] not in ("return", "goto", "switch", "stop") and not succ[-1]:
                ex |= inC[-1]
            changed_me = False
            if ent and n not in keep:
                keep.add(n)
                changed_me = True
            if ent != entry[n] or ex != exitc[n]:
                entry[n] = ent
                exitc[n] = ex
                changed_me = True
            if changed_me:
                for cc in callers_of[n]:
                    dirty.add(cc)
    return keep, entry, sorted(unfixable), inl_targets


def lr_facts(f, lines):
    tail = set()
    indirect_tail = False
    mflr_data = False
    mflr_after_call = False
    seen_call = False
    body = [(li, lines[li].strip()) for li in range(f.start + 1, f.end)]
    code = [(li, s) for li, s in body if s and not s.startswith("//") and s != "REX_GUEST_BARRIER();"]
    for k, (li, s) in enumerate(code):
        prev = code[k - 1][1] if k else ""
        is_call = (
            DIRECT.search(s)
            or INL_CALL.search(s)
            or SAV_REST.search(s)
            or "REX_CALL_INDIRECT_FUNC(" in s
            or HOSTCALL.search(s)
            or "ppc_setjmp(" in s
        )
        if is_call:
            linked = prev.startswith("ctx.lr = ") or prev.startswith("REX_LR_SKIP(") or "auto old_lr" in prev
            if not linked and not s.startswith("{"):
                back = k - 1
                while back >= 0 and code[back][1].startswith(("const auto s_", "{")):
                    back -= 1
                linked = back >= 0 and (
                    code[back][1].startswith("ctx.lr = ") or code[back][1].startswith("REX_LR_SKIP(")
                )
            if not linked:
                md = DIRECT.search(s)
                if md:
                    tail.add(md.group(2))
                elif "REX_CALL_INDIRECT_FUNC(" in s:
                    indirect_tail = True
            seen_call = True
        m = MFLR.match(s)
        if m:
            if seen_call:
                mflr_after_call = True
            reg = m.group(1) or m.group(2)
            pat = re.compile(r"(?<![\w])(?:ctx\.|ll_)?" + reg + r"\.(\w+)|REX_LR_WRITE(?:_SAME)?\((?:ctx\.|ll_)?" + reg + r"\)")
            for _, s2 in code[k + 1 :]:
                if not pat.search(s2):
                    continue
                if re.match(r"^(?:ctx\.|ll_)?" + reg + r"\.(u64|s64) = ", s2) and not pat.search(s2.split("=", 1)[1]):
                    break
                if re.match(
                    r"^(?:REX_DEAD_LR_SAVE\()?REX_STORE_D_U(32|64)\((?:ctx\.r1|r1l)\.u32, -?\d+, (?:ctx\.|ll_)?"
                    + reg
                    + r"\.u(32|64)\)\)?;$",
                    s2,
                ):
                    continue
                if re.match(r"^ctx\.lr = (?:ctx\.|ll_)?" + reg + r"\.u64;$", s2) or re.match(
                    r"^REX_LR_WRITE(?:_SAME)?\((?:ctx\.|ll_)?" + reg + r"\);$", s2
                ):
                    continue
                mflr_data = True
                break
    f.tail = tail
    f.indirect_tail = indirect_tail
    f.mflr_data = mflr_data
    f.mflr_after_call = mflr_after_call


def audit_lr(data, fns, hooked):
    for _, (lines, fl) in data.items():
        for f in fl:
            lr_facts(f, lines)
    keep = set(hooked) | {f.name for f in fns.values() if f.mflr_data} | {f.name for f in fns.values() if f.indirect_tail}
    changed = True
    while changed:
        changed = False
        for f in fns.values():
            if f.name not in keep and f.tail & keep:
                keep.add(f.name)
                changed = True
    return keep


def rewrite(data, fns, na_keep, lr_keep, do_nonarg, do_lr):
    stats = defaultdict(int)
    for p, (lines, fl) in data.items():
        changed = False
        for f in fl:
            local = do_nonarg and f.name not in na_keep
            if local:
                used = set()
                for li in range(f.start + 1, f.end):
                    s = lines[li]
                    if s.lstrip().startswith("//"):
                        continue
                    if "ctx." in s:
                        new = CTX_NONARG.sub(lambda m: (used.add(m.group(1)), m.group(1))[1], s)
                        if new != s:
                            lines[li] = new
                            changed = True
                if used:
                    order = [r for r in REGS if r in used]
                    out_all = "".join(f"REX_NA_OUT({r}); " for r in order)
                    back_all = "".join(f" REX_NA_IN({r});" for r in order)
                    for li in range(f.start + 1, f.end):
                        s = lines[li]
                        if s.lstrip().startswith("//"):
                            continue
                        if s.lstrip().startswith("REX_FUNC_PROLOGUE();"):
                            lines[li] = s + "".join(f" PPCRegister {r}{{}};" for r in order)
                            continue
                        # Check hand-over calls: direct kept calls, REX_INL, indirect calls, setjmp, __save*/__rest*
                        m_dir = DIRECT.search(s)
                        m_inl = INL_CALL.search(s)
                        m_ind = INDIRECT.search(s)
                        m_jmp = SETJMP_CALL.search(s)
                        m_sv = SAV_REST.search(s)
                        if (m_dir and m_dir.group(2) in na_keep) or m_inl or m_ind:
                            m = (
                                m_dir
                                if (m_dir and m_dir.group(2) in na_keep)
                                else (m_inl or m_ind)
                            )
                            at, end = m.start(), m.end()
                            lines[li] = s[:at] + out_all + s[at:end] + back_all + s[end:]
                            stats["handovers"] += 1
                        elif m_jmp:
                            indent_len = len(s) - len(s.lstrip())
                            lines[li] = (
                                s[:indent_len] + out_all + s[indent_len:m_jmp.end()] + back_all + s[m_jmp.end():]
                            )
                            stats["handovers"] += 1
                        elif m_sv and "r12" in used:
                            at, end = m_sv.start(), m_sv.end()
                            lines[li] = s[:at] + "REX_NA_OUT(r12); " + s[at:end] + " REX_NA_IN(r12);" + s[end:]
                            stats["handovers"] += 1
                    stats["localized"] += 1
                    stats["locals"] += len(order)
                    changed = True

            if do_lr and not f.mflr_after_call:
                code = [
                    li
                    for li in range(f.start + 1, f.end)
                    if lines[li].strip()
                    and not lines[li].strip().startswith("//")
                    and lines[li].strip() != "REX_GUEST_BARRIER();"
                ]
                for k, li in enumerate(code):
                    m = LRSET.match(lines[li])
                    if not m or k + 1 >= len(code):
                        continue
                    nxt = lines[code[k + 1]].strip()
                    d = DIRECT.search(nxt)
                    mi = INL_CALL.search(nxt)
                    msv = SAV_REST.search(nxt)
                    skip = False
                    if d and d.group(1) and d.group(2) not in lr_keep and nxt.startswith(("__imp__sub_", "REX_NA_OUT(")):
                        skip = True
                        stats["lr_calls"] += 1
                    elif mi and mi.group(1) not in lr_keep and nxt.startswith(("REX_INL(", "REX_NA_OUT(")):
                        skip = True
                        stats["lr_inl_calls"] += 1
                    elif msv and nxt.startswith(("__save", "__rest", "REX_NA_OUT(")):
                        skip = True
                        stats["lr_save_rest"] += 1
                    if skip:
                        lines[li] = f"{m.group(1)}REX_LR_SKIP({m.group(2)});"
                        changed = True

        if changed:
            open(p, "w", encoding="utf-8", newline="\n").write("\n".join(lines))
            stats["files"] += 1
    return stats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--gen", required=True)
    ap.add_argument("--audit", action="store_true")
    ap.add_argument("--lr", action="store_true")
    ap.add_argument("--nonarg", action="store_true")
    a = ap.parse_args()

    stamp = os.path.join(a.gen, STAMP)
    done = set(open(stamp, encoding="utf-8").read().split()) if os.path.exists(stamp) else set()
    asked = {k for k in ("lr", "nonarg") if getattr(a, k)}
    if asked & done:
        print(f"mw3_call_diet: {' '.join(sorted(asked & done))} already run ({stamp})")
        return 1

    hooked = (
        {"sub_" + addr for addr in hook_bypass_check.hooked(os.path.join(ROOT, "app", "src"))}
        | direct_calls.hooked(a.gen)
    )
    data, fns = load(a.gen)
    na_keep, entry, unfixable, inl_targets = audit_nonarg(data, fns, hooked)
    lr_keep = audit_lr(data, fns, hooked)

    # Any function whose own indirect call may confuse callers on return is safe in na_keep.
    non_ret_unfixable = [u for u in unfixable if u[2] != "return"]
    for n, _, kind, _ in unfixable:
        if kind == "return":
            na_keep.add(n)

    print(
        f"mw3_call_diet [{os.path.basename(os.path.abspath(a.gen))}]: fns={len(fns)}, "
        f"na_keep={len(na_keep)} (entry={sum(1 for v in entry.values() if v)}, inl={len(inl_targets)}, hooked={len(hooked & set(fns))}), "
        f"localizable={len(fns) - len(na_keep)}, lr_keep={len(lr_keep)} (mflr_data={sum(1 for f in fns.values() if f.mflr_data)}, "
        f"indirect_tail={sum(1 for f in fns.values() if f.indirect_tail)}, mflr_after_call={sum(1 for f in fns.values() if f.mflr_after_call)}), "
        f"unfixable_total={len(unfixable)} (non_return={len(non_ret_unfixable)})"
    )
    if non_ret_unfixable and a.nonarg:
        for u in non_ret_unfixable[:10]:
            print("  NON-RETURN UNFIXABLE:", u)
        return 2

    if a.audit or not (a.lr or a.nonarg):
        return 0

    stats = rewrite(data, fns, na_keep, lr_keep, a.nonarg, a.lr)
    print("mw3_call_diet stats: " + ", ".join(f"{k}={v}" for k, v in sorted(stats.items())))
    open(stamp, "w", encoding="utf-8").write(" ".join(sorted(done | asked)) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
