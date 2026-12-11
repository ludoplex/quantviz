#!/usr/bin/env node
// Runs every check on this computer and on your own test machines. There is no hosted CI.
//
//   node test/check.mjs                 everything, on every machine
//   node test/check.mjs --only here     only this computer
//   node test/check.mjs --only NAME     only that machine
//   node test/check.mjs --gui           also open the window here, natively and under Wine
//
// The program and its tests are each built once, as portable executables, and the same two files are
// run everywhere, so a test machine needs nothing but ssh and tar. Machines are listed in a file
// outside the repository, $QUANTVIZ_MACHINES or ~/.config/quantviz/machines.json:
//
//   { "path": ["/dir/with/clang-format"],
//     "machines": [
//       { "name": "mac",     "os": "posix",   "ssh": ["my-mac"] },
//       { "name": "windows", "os": "windows", "ssh": ["my-mac", "my-pc"], "gui": true } ] }
//
// "ssh" is the chain of hosts to go through; all but the last must have a POSIX shell.
//
// Exit status: 0 all passed, 1 something failed, 2 usage, 4 a machine could not be reached.
import { spawnSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync, copyFileSync } from "node:fs";
import { homedir } from "node:os";
import { delimiter, dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";

const ROOT = dirname(dirname(fileURLToPath(import.meta.url)));
const OUT = join(ROOT, "build", "check");
const TABS = ["layers", "matrix", "tensors", "grid", "bits", "snap"];
const SANITIZE = "-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all";
const MINUTE = 60_000;

let args;
try {
  args = parseArgs({ options: { only: { type: "string" }, gui: { type: "boolean" } } }).values;
} catch (e) {
  console.error(`check: ${e.message}`);
  process.exit(2);
}

const configPath =
  process.env.QUANTVIZ_MACHINES ?? join(homedir(), ".config", "quantviz", "machines.json");
const config = existsSync(configPath) ? JSON.parse(readFileSync(configPath, "utf8")) : {};
const machines = config.machines ?? [];
const env = {
  CPM_SOURCE_CACHE: join(homedir(), ".cache", "CPM"),
  WINEDEBUG: "-all",
  ...process.env,
  CTEST_OUTPUT_ON_FAILURE: "1",
  PATH: [...(config.path ?? []), process.env.PATH].join(delimiter),
};
if (args.only && args.only !== "here" && !machines.some((m) => m.name === args.only)) {
  console.error(`check: no machine called "${args.only}" in ${configPath}`);
  process.exit(2);
}

// ---- running things ----

const results = [];

function run(command, argv, options = {}) {
  const r = spawnSync(command, argv, {
    cwd: ROOT,
    env,
    timeout: 10 * MINUTE,
    maxBuffer: 1 << 28,
    ...options,
  });
  const output = `${r.stdout ?? ""}${r.stderr ?? ""}${r.error ? `${r.error.message}\n` : ""}`;
  return { status: r.status ?? -1, output, stdout: r.stdout };
}

// A check is a function that returns null on success or the text to show on failure.
function check(where, what, body) {
  const start = Date.now();
  const problem = body();
  const seconds = ((Date.now() - start) / 1000).toFixed(1);
  results.push({ where, what, state: problem === null ? "ok" : "FAILED" });
  console.log(`${problem === null ? "ok    " : "FAILED"} ${where}: ${what} (${seconds} s)`);
  if (problem !== null) console.log(problem.trimEnd().split("\n").slice(-40).join("\n"));
  return problem === null;
}

function steps(...commands) {
  for (const [command, ...argv] of commands) {
    const r = run(command, argv);
    if (r.status !== 0) return `$ ${command} ${argv.join(" ")}\n${r.output}\nexit ${r.status}`;
  }
  return null;
}

const build = (name) => join(OUT, name);
const configure = (source, name, ...defines) => [
  "cmake",
  "-S",
  source,
  "-B",
  build(name),
  ...defines.map((d) => `-D${d}`),
];
const compile = (name, ...more) => ["cmake", "--build", build(name), "--parallel", ...more];
const ctest = (name) => ["ctest", "--test-dir", build(name)];

// ---- images ----

// A blank or single-colour window is a failure even though the program exits with 0.
function imageProblem(path) {
  if (!existsSync(path)) return `${path} was not written`;
  const bytes = readFileSync(path);
  const header = /^P6\s+(\d+)\s+(\d+)\s+255\s/.exec(bytes.subarray(0, 64).toString("latin1"));
  if (!header) return `${path} is not a PPM image`;
  const colours = new Set();
  for (let i = header[0].length; i + 2 < bytes.length; i += 3)
    colours.add((bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2]);
  return colours.size < 8 ? `${path} has only ${colours.size} colours` : null;
}

const imagesProblem = (dir) =>
  TABS.map((tab) => imageProblem(join(dir, `${tab}.ppm`))).find((p) => p !== null) ?? null;

const shotArgs = (tab) =>
  `--raw sample.bin:0:IQ2_XXS --tab ${tab} --size 1000x640 --shot ${tab}.ppm`.split(" ");

// 40 IQ2_XXS blocks from a fixed pseudo-random sequence
function sampleBlocks() {
  const bytes = Buffer.alloc(40 * 66);
  let x = 1;
  for (let i = 0; i < bytes.length; i++) bytes[i] = (x = (x * 48271) % 2147483647) >> 8;
  for (let b = 0; b < 40; b++) bytes.writeUInt16LE(0x2400 + 8 * b, b * 66); // fp16 scale near 1/64
  return bytes;
}

// ---- this computer ----

const payload = build("payload");
rmSync(payload, { recursive: true, force: true });
mkdirSync(payload, { recursive: true });
writeFileSync(join(payload, "sample.bin"), sampleBlocks());

const portable = check("here", "build the portable program and tests", () => {
  const toolchain = `CMAKE_TOOLCHAIN_FILE=${join(ROOT, "cmake", "cosmocc.cmake")}`;
  const problem = steps(
    configure("standalone", "standalone", toolchain),
    compile("standalone"),
    configure("test", "portable", toolchain, "CMAKE_BUILD_TYPE=Release"),
    compile("portable"),
  );
  if (problem !== null) return problem;
  copyFileSync(join(build("standalone"), "quantviz.com"), join(payload, "quantviz.com"));
  copyFileSync(join(build("portable"), "quantvizTests"), join(payload, "quantvizTests.com"));
  return null;
});

// APE files start through a shell, or through Wine to take the Windows path
function runPortable(launcher, what, where = "here") {
  const inPayload = (argv) => {
    const r = run(launcher, argv, { cwd: payload });
    return r.status === 0 ? null : `${r.output}\nexit ${r.status}`;
  };
  check(where, `${what}: unit tests`, () => inPayload(["./quantvizTests.com"]));
  check(where, `${what}: selftest`, () => inPayload(["./quantviz.com", "--selftest"]));
  if (!args.gui) return;
  check(where, `${what}: draw every tab`, () => {
    for (const tab of TABS) rmSync(join(payload, `${tab}.ppm`), { force: true });
    for (const tab of TABS) {
      const problem = inPayload(["./quantviz.com", ...shotArgs(tab)]);
      if (problem !== null) return problem;
    }
    return imagesProblem(payload);
  });
}

if (!args.only || args.only === "here") {
  check("here", "formatting", () =>
    steps(configure("test", "style"), compile("style", "--target", "check-format")),
  );
  check("here", "unit tests with sanitizers", () =>
    steps(
      configure("test", "sanitize", `CMAKE_C_FLAGS=${SANITIZE}`, `CMAKE_CXX_FLAGS=${SANITIZE}`),
      compile("sanitize"),
      ctest("sanitize"),
    ),
  );
  check("here", "unit tests against the installed package", () => {
    rmSync(build("prefix"), { recursive: true, force: true });
    return steps(
      configure(".", "package", "CMAKE_BUILD_TYPE=Release", `CMAKE_INSTALL_PREFIX=${build("prefix")}`),
      compile("package"),
      ["cmake", "--install", build("package")],
      configure("test", "installed", "TEST_INSTALLED_VERSION=1", `CMAKE_PREFIX_PATH=${build("prefix")}`),
      compile("installed"),
      ctest("installed"),
    );
  });
  if (portable) {
    runPortable("sh", "native");
    if (run("wine", ["--version"]).status === 0) runPortable("wine", "Wine");
    else results.push({ where: "here", what: "Wine: not installed", state: "NOT RUN" });
  }
}

// ---- the other machines ----

const quote = (s) => `'${s.replaceAll("'", `'\\''`)}'`;

// Runs a command on the last host of the chain, through the others.
function remote(chain, command, options) {
  const ssh = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=10"];
  const inner = chain
    .slice(1)
    .reduceRight((cmd, host) => `ssh ${ssh.join(" ")} ${host} ${quote(cmd)}`, command);
  return run("ssh", [...ssh, chain[0], inner], { timeout: 5 * MINUTE, ...options });
}

// Where the files go, and how to unpack, run, fetch and clean up, per kind of system.
const SYSTEMS = {
  posix: {
    probe: "true",
    unpack: "rm -rf /tmp/quantviz-check && mkdir /tmp/quantviz-check && tar -xf - -C /tmp/quantviz-check",
    run: (line) => `cd /tmp/quantviz-check && sh ./${line}`,
    clean: "rm -rf /tmp/quantviz-check",
  },
  windows: {
    probe: "ver",
    unpack:
      '(if exist "%TEMP%\\quantviz-check" rd /s /q "%TEMP%\\quantviz-check") & md "%TEMP%\\quantviz-check" && tar -xf - -C "%TEMP%\\quantviz-check"',
    run: (line) => `cd /d "%TEMP%\\quantviz-check" && ${line}`,
    clean: 'rd /s /q "%TEMP%\\quantviz-check"',
  },
};

for (const { name, os, ssh, gui } of machines) {
  if (!portable || (args.only && args.only !== name)) continue;
  const system = SYSTEMS[os];
  if (!system || !ssh?.length) {
    console.error(`check: ${configPath}: "${name}" needs "ssh" and "os" (posix or windows)`);
    process.exit(2);
  }
  if (remote(ssh, system.probe, { timeout: MINUTE / 2 }).status !== 0) {
    results.push({ where: name, what: "could not be reached", state: "NOT RUN" });
    console.log(`NOT RUN ${name}: could not be reached`);
    continue;
  }
  const on = (line) => {
    const r = remote(ssh, system.run(line));
    return r.status === 0 ? null : `${r.output}\nexit ${r.status}`;
  };
  const copied = check(name, "copy the files", () => {
    const tar = run("tar", ["-C", payload, "-cf", "-", "quantviz.com", "quantvizTests.com", "sample.bin"]);
    const r = remote(ssh, system.unpack, { input: tar.stdout });
    return r.status === 0 ? null : r.output;
  });
  if (copied) {
    check(name, "unit tests", () => on("quantvizTests.com"));
    check(name, "selftest", () => on("quantviz.com --selftest"));
    if (gui) {
      check(name, "draw every tab", () => {
        for (const tab of TABS) {
          const problem = on(`quantviz.com ${shotArgs(tab).join(" ")}`);
          if (problem !== null) return problem;
        }
        const dir = build(`shots-${name}`);
        rmSync(dir, { recursive: true, force: true });
        mkdirSync(dir, { recursive: true });
        const command = system.run("X").replace(/(sh \.\/)?X$/, "");
        const tar = remote(ssh, `${command}tar -cf - ${TABS.map((t) => `${t}.ppm`).join(" ")}`);
        run("tar", ["-C", dir, "-xf", "-"], { input: tar.stdout });
        return imagesProblem(dir);
      });
    }
  }
  remote(ssh, system.clean);
}

// ---- summary ----

const count = (state) => results.filter((r) => r.state === state).length;
console.log(`\n${count("ok")} passed, ${count("FAILED")} failed, ${count("NOT RUN")} not run`);
for (const r of results) if (r.state !== "ok") console.log(`  ${r.state}: ${r.where}: ${r.what}`);
process.exit(count("FAILED") ? 1 : count("NOT RUN") ? 4 : 0);
