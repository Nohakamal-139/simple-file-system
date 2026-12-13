import fnmatch
import json
import os
import platform
import re
import shlex
import subprocess
import tempfile
from flask import Flask, jsonify, render_template, request

app = Flask(__name__)

STATE_FILE = "disk_state.json"


def get_cpp_engine():
  if platform.system() == "Windows":
    for name in ("OS.exe", "os_engine.exe", "os_simulator.exe"):
      if os.path.exists(name):
        return name
    subprocess.run(
        ["g++", "main.cpp", "VirtualDisk.cpp", "-o", "OS.exe"], check=True
    )
    return "OS.exe"
  else:
    for name in ("./OS", "./os_engine", "./os_simulator"):
      if os.path.exists(name):
        return name
    subprocess.run(
        ["g++", "main.cpp", "VirtualDisk.cpp", "-o", "os_engine"], check=True
    )
    return "./os_engine"


def run_cpp(args):
  engine = get_cpp_engine()
  proc = subprocess.run([engine] + args, capture_output=True, text=True)
  if proc.returncode != 0:
    msg = (proc.stderr or proc.stdout or "C++ Engine error").strip()
    return False, msg
  return True, (proc.stdout or "").strip()


def run_cpp_with_payload(cmd_name, dir_path, filename, content, extra=None):
  tmp = tempfile.NamedTemporaryFile(
      mode="w", encoding="utf-8", delete=False, suffix=".tmp"
  )
  try:
    tmp.write(content)
    tmp.close()
    args = [cmd_name, dir_path, filename, tmp.name]
    if extra:
      args.extend(extra)
    return run_cpp(args)
  finally:
    if os.path.exists(tmp.name):
      os.remove(tmp.name)


def load_state():
  if not os.path.exists(STATE_FILE):
    run_cpp(["init"])
  with open(STATE_FILE, "r", encoding="utf-8") as f:
    return json.load(f)


def normalize_path(path):
  if not path or path.strip() == "":
    return "/"
  return "/" + "/".join(p for p in path.strip().split("/") if p)


def resolve_path(cwd, target):
  if not target or target == ".":
    return normalize_path(cwd)
  if target == "~":
    return "/"
  if target.startswith("~/"):
    raw = "/" + target[2:]
  elif target.startswith("/"):
    raw = target
  else:
    raw = cwd.rstrip("/") + "/" + target

  parts = []
  for p in raw.split("/"):
    if not p or p == ".":
      continue
    elif p == "..":
      if parts:
        parts.pop()
    else:
      parts.append(p)
  return "/" + "/".join(parts)


def split_parent_name(abs_path):
  abs_path = normalize_path(abs_path)
  if abs_path == "/":
    return "/", ""
  parts = abs_path.strip("/").split("/")
  return normalize_path("/" + "/".join(parts[:-1])), parts[-1]


def find_file(state, path, name):
  path = normalize_path(path)
  for f in state["files"]:
    if f["path"] == path and f["name"] == name:
      return f
  return None


def perm_to_rwx(octal_str, is_dir=False):
  prefix = "d" if is_dir else "-"
  octal_str = str(octal_str or ("755" if is_dir else "644")).zfill(3)[-3:]
  res = prefix
  for ch in octal_str:
    val = int(ch) if ch.isdigit() else 0
    res += "r" if (val & 4) else "-"
    res += "w" if (val & 2) else "-"
    res += "x" if (val & 1) else "-"
  return res


def can_read(file_obj):
  return bool(int(str(file_obj.get("permissions", "644")).zfill(3)[0]) & 4)


def apply_chmod(current_perm, mode_str):
  current_perm = str(current_perm or "644").zfill(3)
  if re.fullmatch(r"[0-7]{3}", mode_str):
    return mode_str
  digits = [int(c) for c in current_perm]
  who_map = {"u": [0], "g": [1], "o": [2], "a": [0, 1, 2]}
  perm_map = {"r": 4, "w": 2, "x": 1}
  for clause in mode_str.split(","):
    m = re.fullmatch(r"([ugoa]*)([+\-=])([rwx]*)", clause.strip())
    if not m:
      return None
    who, op, perms = m.groups()
    who = who or "a"
    mask = sum(perm_map[p] for p in perms)
    targets = set()
    for w in who:
      targets.update(who_map[w])
    for idx in targets:
      if op == "+":
        digits[idx] |= mask
      elif op == "-":
        digits[idx] &= ~mask
      elif op == "=":
        digits[idx] = mask
  return "".join(str(d) for d in digits)


# ==================== WEB ROUTES ====================


@app.route("/")
def dashboard():
  run_cpp(["init"])
  return render_template("index.html", data=load_state())


@app.route("/api/create", methods=["POST"])
def create_file():
  req = request.get_json(silent=True) or {}
  filename = (req.get("filename") or "").strip()
  content = req.get("content", "")
  path = normalize_path(req.get("path", "/Documents"))

  ok, msg = run_cpp_with_payload("create", path, filename, content)
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/update", methods=["POST"])
def update_file():
  req = request.get_json(silent=True) or {}
  filename = req.get("filename")
  path = normalize_path(req.get("path", "/"))
  new_content = req.get("content", "")

  ok, msg = run_cpp_with_payload("update", path, filename, new_content)
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/chmod", methods=["POST"])
def chmod_file():
  req = request.get_json(silent=True) or {}
  filename = req.get("filename")
  path = normalize_path(req.get("path", "/"))
  mode = str(req.get("mode", "644")).strip()

  state = load_state()
  target = find_file(state, path, filename)
  if not target:
    return jsonify({"success": False, "error": "File not found."})

  new_perm = apply_chmod(target.get("permissions", "644"), mode)
  if new_perm is None:
    return jsonify({"success": False, "error": f"Invalid mode: {mode}"})

  ok, msg = run_cpp(["chmod", path, filename, new_perm])
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/delete", methods=["POST"])
def delete_file():
  req = request.get_json(silent=True) or {}
  filename = req.get("filename")
  path = normalize_path(req.get("path", "/"))

  ok, msg = run_cpp(["delete", path, filename])
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/mkdir", methods=["POST"])
def make_dir():
  req = request.get_json(silent=True) or {}
  dir_path = normalize_path(req.get("path", ""))
  if dir_path == "/":
    return jsonify({"success": False, "error": "Invalid directory path."})

  ok, msg = run_cpp(["mkdir", dir_path])
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/rmdir", methods=["POST"])
def remove_dir():
  req = request.get_json(silent=True) or {}
  dir_path = normalize_path(req.get("path", ""))
  ok, msg = run_cpp(["rmdir", dir_path])
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


@app.route("/api/reset", methods=["POST"])
def reset_disk():
  ok, msg = run_cpp(["reset"])
  if not ok:
    return jsonify({"success": False, "error": msg})
  return jsonify({"success": True, "state": load_state()})


# ==================== LINUX TERMINAL ENGINE ====================


def split_redirection(cmd_str):
  in_quote = None
  i = 0
  while i < len(cmd_str):
    ch = cmd_str[i]
    if ch in ('"', "'"):
      if in_quote is None:
        in_quote = ch
      elif in_quote == ch:
        in_quote = None
    elif in_quote is None and ch == ">":
      if i + 1 < len(cmd_str) and cmd_str[i + 1] == ">":
        return cmd_str[:i].strip(), ">>", cmd_str[i + 2 :].strip()
      return cmd_str[:i].strip(), ">", cmd_str[i + 1 :].strip()
    i += 1
  return cmd_str.strip(), None, None


@app.route("/api/terminal", methods=["POST"])
def run_terminal():
  req = request.get_json(silent=True) or {}
  raw_cmd = (req.get("command") or "").strip()
  cwd = normalize_path(req.get("cwd", "/"))
  history = req.get("history", [])

  state = load_state()
  if cwd not in state["directories"]:
    cwd = "/"

  if not raw_cmd:
    return jsonify({"output": "", "cwd": cwd, "state": state})

  cmd_part, redir_op, redir_target = split_redirection(raw_cmd)
  try:
    tokens = shlex.split(cmd_part)
  except ValueError as e:
    return jsonify({"output": f"bash: syntax error: {e}", "cwd": cwd, "state": state})

  if not tokens:
    return jsonify({"output": "", "cwd": cwd, "state": state})

  cmd = tokens[0]
  args = tokens[1:]
  out = ""
  mutated = False

  if cmd == "clear":
    return jsonify({"clear": True, "output": "", "cwd": cwd, "state": state})

  elif cmd == "help":
    out = (
        "Supported Commands (Backed by C++ VirtualDisk Engine):\n"
        "  Navigation : pwd, cd [dir], ls [-l|-a|-lh|-t|-S], tree [dir]\n"
        "  Files      : touch <file>, echo [-e] \"text\" [>|>> file], cat [-n] <file>\n"
        "               cp <src> <dst>, mv <src> <dst>, rm [-r] <target>\n"
        "  Dirs       : mkdir <dir>, rmdir <empty_dir>\n"
        "  Search/View: head [-n N] <file>, tail [-n N] <file>, wc [-l|-w|-c] <file>\n"
        "               sort [-r] <file>, grep [-i|-n] \"pat\" <file>, find [dir] -name \"pat\"\n"
        "  Perms/Disk : chmod <mode|u+w|u-w> <file>, df [-h], du [-h] [dir]\n"
        "  System     : uname [-a], id, whoami, history, man <cmd>, clear"
    )

  elif cmd == "man":
    manuals = {
        "ls": "ls [-l] [-a] [-lh] [-t] [-S] [path] — List directory contents.",
        "cd": "cd [path|..|~] — Change working directory.",
        "pwd": "pwd — Print current directory path.",
        "mkdir": "mkdir <dir> — Create directory in C++ FileSystem.",
        "rmdir": "rmdir <dir> — Remove empty directory.",
        "touch": "touch <file> — Create empty file.",
        "rm": "rm [-r] <target> — Delete file/dir and free blocks in VirtualDisk.",
        "cp": "cp <src> <dst> — Copy file and allocate blocks in VirtualDisk.",
        "mv": "mv <src> <dst> — Move or rename file.",
        "cat": "cat [-n] <file...> — Read file content from my_os_disk.dat.",
        "echo": "echo [-e] \"str\" [>|>> file] — Write/append text to disk blocks.",
        "chmod": "chmod <755|644|444|u-w|u+w> <file> — Change file permissions.",
        "head": "head [-n N] <file> — Show first N lines.",
        "tail": "tail [-n N] <file> — Show last N lines.",
        "wc": "wc [-l|-w|-c] <file> — Count lines, words, bytes.",
        "sort": "sort [-r] <file> — Sort lines.",
        "grep": "grep [-i|-n] \"pat\" <file> — Search text in file.",
        "find": "find [path] -name \"pat\" — Search files by name.",
        "df": "df [-h] — Show VirtualDisk free & used space.",
        "du": "du [-h] [dir] — Show directory disk usage.",
    }
    out = manuals.get(args[0], f"No manual entry for {args[0]}") if args else "Try: man ls"

  elif cmd == "history":
    out = "\n".join(f"  {i+1}  {h}" for i, h in enumerate(history))

  elif cmd == "pwd":
    out = cwd

  elif cmd == "whoami":
    out = "student"

  elif cmd == "id":
    out = "uid=1000(student) gid=1000(vfs) groups=1000(vfs)"

  elif cmd == "uname":
    out = "Linux vfs-cpp 5.15.0 #1 SMP x86_64 GNU/Linux" if "-a" in args else "Linux"

  elif cmd == "cd":
    target = args[0] if args else "/"
    dest = resolve_path(cwd, target)
    if dest in state["directories"]:
      cwd = dest
    else:
      out = f"bash: cd: {target}: No such directory"

  elif cmd == "ls":
    flags = "".join(a[1:] for a in args if a.startswith("-"))
    paths = [a for a in args if not a.startswith("-")]
    target_dir = resolve_path(cwd, paths[0]) if paths else cwd

    if target_dir not in state["directories"]:
      p_dir, f_name = split_parent_name(target_dir)
      f_obj = find_file(state, p_dir, f_name)
      if f_obj:
        if "l" in flags:
          rwx = perm_to_rwx(f_obj["permissions"], False)
          sz = f"{f_obj['size']}B" if "h" in flags else str(f_obj["size"])
          out = f"{rwx}  1 student vfs {sz:>5}  {f_obj['name']}"
        else:
          out = f_obj["name"]
      else:
        out = f"ls: cannot access '{paths[0]}': No such file or directory"
    else:
      prefix = "/" if target_dir == "/" else target_dir + "/"
      subdirs = [
          d[len(prefix):]
          for d in state["directories"]
          if d != target_dir and d.startswith(prefix) and "/" not in d[len(prefix):]
      ]
      files_here = [f for f in state["files"] if f["path"] == target_dir]
      entries = []
      if "a" in flags:
        entries.extend([
            {"name": ".", "is_dir": True, "size": 64, "perm": "755"},
            {"name": "..", "is_dir": True, "size": 64, "perm": "755"},
        ])
      for d in sorted(subdirs):
        entries.append({"name": d, "is_dir": True, "size": 64, "perm": "755"})
      for f in files_here:
        if not f["name"].startswith(".") or "a" in flags:
          entries.append({
              "name": f["name"],
              "is_dir": False,
              "size": f["size"],
              "perm": f.get("permissions", "644"),
          })
      if "S" in flags:
        entries.sort(key=lambda x: x["size"], reverse=True)
      elif "t" in flags:
        entries.reverse()
      if "l" in flags:
        lines = [f"total {len(entries)}"]
        for e in entries:
          rwx = perm_to_rwx(e["perm"], e["is_dir"])
          sz = f"{e['size']}B" if "h" in flags else str(e["size"])
          suffix = "/" if e["is_dir"] else ""
          lines.append(f"{rwx}  1 student vfs {sz:>5}  {e['name']}{suffix}")
        out = "\n".join(lines)
      else:
        out = "   ".join((e["name"] + "/" if e["is_dir"] else e["name"]) for e in entries)

  elif cmd == "tree":
    target_dir = resolve_path(cwd, args[0]) if args else cwd
    if target_dir not in state["directories"]:
      out = f"tree: '{args[0]}': No such directory"
    else:
      lines = [target_dir]

      def build_tree_txt(curr_dir, prefix_str):
        p_fix = "/" if curr_dir == "/" else curr_dir + "/"
        sub_d = sorted(
            d for d in state["directories"]
            if d != curr_dir and d.startswith(p_fix) and "/" not in d[len(p_fix):]
        )
        sub_f = sorted(
            (f for f in state["files"] if f["path"] == curr_dir),
            key=lambda x: x["name"],
        )
        items = [("dir", d) for d in sub_d] + [("file", f) for f in sub_f]
        for idx, (kind, obj) in enumerate(items):
          is_last = idx == len(items) - 1
          branch = "└── " if is_last else "├── "
          next_pref = prefix_str + ("    " if is_last else "│   ")
          if kind == "dir":
            lines.append(f"{prefix_str}{branch}{obj.strip('/').split('/')[-1]}/")
            build_tree_txt(obj, next_pref)
          else:
            lines.append(
                f"{prefix_str}{branch}{obj['name']} ({obj['size']}B, blocks {obj['blocks']})"
            )

      build_tree_txt(target_dir, "")
      out = "\n".join(lines)

  elif cmd == "mkdir":
    targets = [a for a in args if not a.startswith("-")]
    if not targets:
      out = "mkdir: missing operand"
    else:
      msgs = []
      for t in targets:
        dest = resolve_path(cwd, t)
        ok, msg = run_cpp(["mkdir", dest])
        if ok:
          mutated = True
        else:
          msgs.append(f"mkdir: {msg}")
      out = "\n".join(msgs)

  elif cmd == "rmdir":
    if not args:
      out = "rmdir: missing operand"
    else:
      dest = resolve_path(cwd, args[0])
      if dest == "/":
        out = "rmdir: failed to remove '/': Permission denied"
      elif dest not in state["directories"]:
        out = f"rmdir: failed to remove '{args[0]}': No such directory"
      else:
        p_fix = dest + "/"
        has_children = any(d.startswith(p_fix) for d in state["directories"]) or any(
            f["path"] == dest or f["path"].startswith(p_fix) for f in state["files"]
        )
        if has_children:
          out = f"rmdir: failed to remove '{args[0]}': Directory not empty"
        else:
          ok, msg = run_cpp(["rmdir", dest])
          if ok:
            mutated = True
          else:
            out = f"rmdir: {msg}"

  elif cmd == "touch":
    if not args:
      out = "touch: missing file operand"
    else:
      msgs = []
      for t in args:
        p_dir, f_name = split_parent_name(resolve_path(cwd, t))
        if not find_file(state, p_dir, f_name):
          ok, msg = run_cpp_with_payload("create", p_dir, f_name, "")
          if ok:
            mutated = True
          else:
            msgs.append(f"touch: {msg}")
      out = "\n".join(msgs)

  elif cmd == "echo":
    interpret_escapes = False
    echo_args = list(args)
    if echo_args and echo_args[0] == "-e":
      interpret_escapes = True
      echo_args = echo_args[1:]
    text = " ".join(echo_args)
    if interpret_escapes:
      text = text.replace("\\n", "\n").replace("\\t", "\t")
    if redir_op and redir_target:
      p_dir, f_name = split_parent_name(resolve_path(cwd, redir_target))
      existing = find_file(state, p_dir, f_name)
      if existing:
        new_txt = (existing["content"] + "\n" + text) if (redir_op == ">>" and existing["content"]) else text
        ok, msg = run_cpp_with_payload("update", p_dir, f_name, new_txt)
      else:
        ok, msg = run_cpp_with_payload("create", p_dir, f_name, text)
      if ok:
        mutated = True
      else:
        out = f"bash: {redir_target}: {msg}"
    else:
      out = text

  elif cmd == "cat":
    numbered = "-n" in args
    files_arg = [a for a in args if not a.startswith("-")]
    if not files_arg:
      out = "cat: missing file operand"
    else:
      chunks = []
      for t in files_arg:
        p_dir, f_name = split_parent_name(resolve_path(cwd, t))
        f_obj = find_file(state, p_dir, f_name)
        if not f_obj:
          chunks.append(f"cat: {t}: No such file or directory")
        elif not can_read(f_obj):
          chunks.append(f"cat: {t}: Permission denied")
        elif numbered:
          chunks.append("\n".join(f"  {i+1:3d}  {ln}" for i, ln in enumerate(f_obj["content"].split("\n"))))
        else:
          chunks.append(f_obj["content"])
      out = "\n".join(chunks)

  elif cmd in ("head", "tail"):
    n_lines = 10
    target_file = None
    i = 0
    while i < len(args):
      if args[i] == "-n" and i + 1 < len(args) and args[i + 1].isdigit():
        n_lines = int(args[i + 1])
        i += 2
      elif args[i].startswith("-") and args[i][1:].isdigit():
        n_lines = int(args[i][1:])
        i += 1
      else:
        target_file = args[i]
        i += 1
    if not target_file:
      out = f"{cmd}: missing file operand"
    else:
      p_dir, f_name = split_parent_name(resolve_path(cwd, target_file))
      f_obj = find_file(state, p_dir, f_name)
      if not f_obj:
        out = f"{cmd}: cannot open '{target_file}': No such file"
      else:
        lines = f_obj["content"].split("\n")
        out = "\n".join(lines[:n_lines] if cmd == "head" else lines[-n_lines:])

  elif cmd == "wc":
    flags = "".join(a[1:] for a in args if a.startswith("-"))
    files_arg = [a for a in args if not a.startswith("-")]
    if not files_arg:
      out = "wc: missing file operand"
    else:
      p_dir, f_name = split_parent_name(resolve_path(cwd, files_arg[0]))
      f_obj = find_file(state, p_dir, f_name)
      if not f_obj:
        out = f"wc: {files_arg[0]}: No such file"
      else:
        txt = f_obj["content"]
        l_cnt = len(txt.splitlines()) if txt else 0
        w_cnt = len(txt.split())
        c_cnt = len(txt)
        if not flags:
          out = f" {l_cnt}  {w_cnt}  {c_cnt} {files_arg[0]}"
        else:
          parts = []
          if "l" in flags:
            parts.append(str(l_cnt))
          if "w" in flags:
            parts.append(str(w_cnt))
          if "c" in flags:
            parts.append(str(c_cnt))
          out = "  ".join(parts) + f" {files_arg[0]}"

  elif cmd == "sort":
    rev = "-r" in args
    files_arg = [a for a in args if not a.startswith("-")]
    if not files_arg:
      out = "sort: missing file operand"
    else:
      p_dir, f_name = split_parent_name(resolve_path(cwd, files_arg[0]))
      f_obj = find_file(state, p_dir, f_name)
      if not f_obj:
        out = f"sort: cannot read: {files_arg[0]}: No such file"
      else:
        lines = f_obj["content"].splitlines()
        lines.sort(reverse=rev)
        out = "\n".join(lines)

  elif cmd == "grep":
    flags = "".join(a[1:] for a in args if a.startswith("-"))
    pos = [a for a in args if not a.startswith("-")]
    if len(pos) < 2:
      out = 'Usage: grep [-i|-n] "pattern" <file>'
    else:
      pattern, target_file = pos[0], pos[1]
      p_dir, f_name = split_parent_name(resolve_path(cwd, target_file))
      f_obj = find_file(state, p_dir, f_name)
      if not f_obj:
        out = f"grep: {target_file}: No such file"
      else:
        matches = []
        pat_cmp = pattern.lower() if "i" in flags else pattern
        for idx, line in enumerate(f_obj["content"].splitlines(), 1):
          hay = line.lower() if "i" in flags else line
          if pat_cmp in hay:
            matches.append(f"{idx}:{line}" if "n" in flags else line)
        out = "\n".join(matches) if matches else "(no matches found)"

  elif cmd == "find":
    search_root = "/"
    pattern = "*"
    if "-name" in args:
      n_idx = args.index("-name")
      if n_idx > 0:
        search_root = resolve_path(cwd, args[0])
      if n_idx + 1 < len(args):
        pattern = args[n_idx + 1]
    elif args:
      search_root = resolve_path(cwd, args[0])
    prefix = "/" if search_root == "/" else search_root + "/"
    found = []
    for d in state["directories"]:
      if d == search_root or d.startswith(prefix):
        d_name = "/" if d == "/" else d.split("/")[-1]
        if fnmatch.fnmatch(d_name, pattern):
          found.append(d)
    for f in state["files"]:
      if f["path"] == search_root or f["path"].startswith(prefix):
        if fnmatch.fnmatch(f["name"], pattern):
          found.append(f"{'' if f['path'] == '/' else f['path']}/{f['name']}")
    out = "\n".join(sorted(found)) if found else "(no results)"

  elif cmd == "rm":
    recursive = "-r" in args or "-rf" in args
    targets = [a for a in args if not a.startswith("-")]
    if not targets:
      out = "rm: missing operand"
    else:
      msgs = []
      for t in targets:
        abs_t = resolve_path(cwd, t)
        if abs_t in state["directories"]:
          if not recursive:
            msgs.append(f"rm: cannot remove '{t}': Is a directory (use -r)")
          else:
            ok, msg = run_cpp(["rmdir", abs_t])
            if ok:
              mutated = True
            else:
              msgs.append(f"rm: {msg}")
        else:
          p_dir, f_name = split_parent_name(abs_t)
          ok, msg = run_cpp(["delete", p_dir, f_name])
          if ok:
            mutated = True
          else:
            msgs.append(f"rm: {msg}")
      out = "\n".join(msgs)

  elif cmd == "cp":
    pos = [a for a in args if not a.startswith("-")]
    if len(pos) < 2:
      out = "cp: missing file operand"
    else:
      p_src, n_src = split_parent_name(resolve_path(cwd, pos[0]))
      f_src = find_file(state, p_src, n_src)
      if not f_src:
        out = f"cp: cannot stat '{pos[0]}': No such file"
      else:
        dst = resolve_path(cwd, pos[1])
        if dst in state["directories"]:
          dst_dir, dst_name = dst, n_src
        else:
          dst_dir, dst_name = split_parent_name(dst)
        op = "update" if find_file(state, dst_dir, dst_name) else "create"
        ok, msg = run_cpp_with_payload(op, dst_dir, dst_name, f_src["content"])
        if ok:
          mutated = True
        else:
          out = f"cp: {msg}"

  elif cmd == "mv":
    if len(args) < 2:
      out = "mv: missing file operand"
    else:
      p_src, n_src = split_parent_name(resolve_path(cwd, args[0]))
      dst = resolve_path(cwd, args[1])
      if dst in state["directories"]:
        dst_dir, dst_name = dst, n_src
      else:
        dst_dir, dst_name = split_parent_name(dst)
      ok, msg = run_cpp(["mvfile", p_src, n_src, dst_dir, dst_name])
      if ok:
        mutated = True
      else:
        out = f"mv: {msg}"

  elif cmd == "chmod":
    if len(args) < 2:
      out = "Usage: chmod <mode> <file>"
    else:
      mode, target = args[0], args[1]
      p_dir, f_name = split_parent_name(resolve_path(cwd, target))
      f_obj = find_file(state, p_dir, f_name)
      if not f_obj:
        out = f"chmod: cannot access '{target}': No such file"
      else:
        new_p = apply_chmod(f_obj.get("permissions", "644"), mode)
        if new_p is None:
          out = f"chmod: invalid mode: '{mode}'"
        else:
          ok, msg = run_cpp(["chmod", p_dir, f_name, new_p])
          if ok:
            mutated = True
          else:
            out = f"chmod: {msg}"

  elif cmd == "df":
    human = "-h" in args
    total_b = state["totalBlocks"] * state["blockSize"]
    used_b = state["usedBlocks"] * state["blockSize"]
    free_b = state["freeBlocks"] * state["blockSize"]
    if human:
      out = (
          f"{'Filesystem':<16} {'Size':>7} {'Used':>7} {'Avail':>7} {'Use%':>6} Mounted on\n"
          f"{'/dev/vdisk0':<16} {str(total_b)+'B':>7} {str(used_b)+'B':>7} {str(free_b)+'B':>7} {str(round(state['usagePercent']))+'%':>6} /"
      )
    else:
      out = (
          f"{'Filesystem':<16} {'64B-blks':>8} {'Used':>6} {'Avail':>6} {'Use%':>6} Mounted on\n"
          f"{'/dev/vdisk0':<16} {state['totalBlocks']:>8} {state['usedBlocks']:>6} {state['freeBlocks']:>6} {str(round(state['usagePercent']))+'%':>6} /"
      )

  elif cmd == "du":
    human = "-h" in args
    paths = [a for a in args if not a.startswith("-")]
    target = resolve_path(cwd, paths[0]) if paths else cwd
    if target not in state["directories"]:
      out = f"du: cannot access '{paths[0]}': No such directory"
    else:
      prefix = "/" if target == "/" else target + "/"
      lines = []
      for d in sorted(d for d in state["directories"] if d == target or d.startswith(prefix)):
        d_prefix = "/" if d == "/" else d + "/"
        sz = sum(f["size"] for f in state["files"] if f["path"] == d or f["path"].startswith(d_prefix))
        lbl = f"{sz}B" if human else str(sz)
        lines.append(f"{lbl:<8} {d}")
      out = "\n".join(lines)

  else:
    out = f"bash: {cmd}: command not found (type 'help' for commands)"

  return jsonify({"output": out, "cwd": cwd, "state": load_state()})


if __name__ == "__main__":
  run_cpp(["init"])
  app.run(debug=True, port=5000)