import argparse
import collections
import contextlib
import gzip
import hashlib
import http.server
import random
import re
import shutil
import sys
import tempfile
import threading
import time
import unittest
import urllib.parse
import zlib
from pathlib import Path

import web_run

TEMPLATES = Path(__file__).resolve().parent.parent / "EngineAssets" / "Templates" / "Web"
FOLDER = "Build/0123456789abcdef"
PACKAGE_NAME, MODULE_NAME, SCRIPT_NAME = "Content.slpak", "Game.wasm", "Game.js"
PART = 65536
STALL = 1500
SHORTENED = {"PART_BYTES": PART, "STALL_MILLISECONDS": STALL, "PAUSE_MILLISECONDS": 20, "LONGEST_PAUSE_MILLISECONDS": 160}
FOREVER = 1000
TRICKLE = 4000
TIMEOUT = 60
BROWSER = None

Fault = collections.namedtuple("Fault", "kind at seconds", defaults=(0, TIMEOUT))
Request = collections.namedtuple("Request", "name start status")

GAME = r"""
function ShalltearModule(options) {
	const digest = async (bytes) => [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))]
		.map((byte) => byte.toString(16).padStart(2, "0")).join("");
	options.instantiateWasm({}, async (instance, module) => {
		const content = await options.shalltearContent["Data/Content.slpak"].arrayBuffer();
		await post("/log", `started ${await digest(content)} ${await digest(WebAssembly.Module.customSections(module, "probe")[0])}`);
		await post("/log", `bars ${bars.join(" ")}`);
		await stored(query.get("stored")?.split(",")[visit - 1]);
		if (visit < option("visits")) {
			location.reload();
		} else {
			post("/exit", "0");
		}
	});
}
"""

WATCH = r"""
const query = new URLSearchParams(location.search);
const option = (name) => Number(query.get(name) ?? 0);
const visit = Number(sessionStorage.getItem("visit") ?? 0) + 1;
const bars = [];
let posted = Promise.resolve();
let presses = option("press");
sessionStorage.setItem("visit", visit);

const send = self.fetch;
function post(path, text) {
	posted = posted.then(() => send(path, { method: "POST", body: text }));
	return posted;
}

async function stored(expected) {
	for (let found; expected && found !== expected;) {
		const keys = await (await caches.open("shalltear-content")).keys();
		const hashes = keys.map((request) => request.url.split("/content/")[1].split("/")[0]);
		found = [...new Set(hashes)].map((hash) => `${hash}:${hashes.filter((other) => other === hash).length}`).join(" ") || "none";
		await new Promise((done) => setTimeout(done, 20));
	}
}

function observe(id, changed) {
	const element = document.getElementById(id);
	const text = () => (element.hidden ? "" : element.querySelector("[data-shalltear-text]").textContent);
	let last = text();
	new MutationObserver(() => {
		if (text() !== last) {
			last = text();
			changed(last, element);
		}
	}).observe(element, { attributes: true, childList: true, subtree: true });
}

addEventListener("unhandledrejection", (event) => post("/log", `unhandled ${event.reason}`));
post("/log", `visit ${visit}`);
observe("shalltear-progress", (text) => text && bars.push(parseInt(text)));
observe("shalltear-error", async (text, card) => {
	await post("/log", `card ${text}`);
	if (text && presses > 0) {
		presses -= 1;
		card.querySelector("[data-shalltear-retry]").click();
	}
});

const read = ReadableStreamDefaultReader.prototype.read;
ReadableStreamDefaultReader.prototype.read = async function () {
	const result = await read.call(this);
	send("/read", { method: "POST", body: String(result.value?.byteLength ?? 0) });
	return result;
};
Object.defineProperty(navigator, "gpu", { value: { requestAdapter: async () => ({ features: new Set() }) }, configurable: true });
WebAssembly.Suspending ??= function () {};
const compile = WebAssembly.compileStreaming;
WebAssembly.compileStreaming = async (response) => {
	const module = await compile.call(WebAssembly, response);
	await new Promise((done) => setTimeout(done, option("compile")));
	return module;
};
if (query.has("cut")) {
	let cuts = 2;
	self.fetch = async (url, options) => {
		const response = await send(url, options);
		if (!String(url).endsWith(query.get("file")) || cuts === 0) {
			return response;
		}
		cuts -= 1;
		return new Response((await response.arrayBuffer()).slice(0, option("cut")), { status: response.status, headers: response.headers });
	};
}
if (query.has("room") || query.has("slow")) {
	const put = Cache.prototype.put;
	let room = query.has("room") ? option("room") : Infinity;
	Cache.prototype.put = async function (...words) {
		await new Promise((done) => setTimeout(done, option("slow")));
		room -= 1;
		if (room < 0) {
			throw new DOMException("no room", "QuotaExceededError");
		}
		return put.apply(this, words);
	};
}
if (query.has("refused")) {
	CacheStorage.prototype.open = () => Promise.reject(new DOMException("refused", "SecurityError"));
}
if (query.has("reload") && visit === 1) {
	stored(query.get("reload")).then(() => location.reload());
}
"""


def leb(value):
	encoded = bytearray()
	while value > 0x7F:
		encoded.append(value & 0x7F | 0x80)
		value >>= 7
	return bytes(encoded) + bytes([value])


PACKAGE = random.Random(1).randbytes(300_000)
PROBE = random.Random(2).randbytes(200_000)
SECTION = b"\x05probe" + PROBE
MODULE = b"\0asm\1\0\0\0" + b"\0" + leb(len(SECTION)) + SECTION
STARTED = f"started {hashlib.sha256(PACKAGE).hexdigest()} {hashlib.sha256(PROBE).hexdigest()}"


def loader():
	text = (TEMPLATES / "ShalltearLoader.js").read_text(encoding="utf-8")
	for name, value in SHORTENED.items():
		text, count = re.subn(rf"const {name} = \d+;", f"const {name} = {value};", text)
		if count != 1:
			raise AssertionError(f"{count} declaration(s) of {name} in the loader")
	return text.encode("utf-8")


def page(caching=True, content="aa"):
	boot = (f'<script>{WATCH}</script>\n<script src="{FOLDER}/ShalltearLoader.js" data-module="Game" data-families="" data-isolation="1" '
			f'data-floor="Chrome 137" data-caching="{int(caching)}" '
			f'data-files="{PACKAGE_NAME}:{len(PACKAGE)}:{content} {MODULE_NAME}:{len(MODULE)}:bb"></script>')
	text = (TEMPLATES / "index.html").read_text(encoding="utf-8")
	for name, value in {"TITLE": "loader", "HEAD": "", "BOOT": boot}.items():
		text = text.replace("{{SHALLTEAR_" + name + "}}", value)
	return text.encode("utf-8")


class Answer(http.server.BaseHTTPRequestHandler):
	protocol_version = "HTTP/1.1"

	def log_message(self, *_):
		pass

	@staticmethod
	def decoded(headers, piece, at):
		if "Content-Encoding" not in headers:
			return len(piece)
		return len(zlib.decompressobj(wbits=31).decompress(piece)) if at == 0 else 0

	def answer(self, status, headers=(), length=0):
		self.send_response(status)
		if self.server.isolated:
			self.send_header("Cross-Origin-Opener-Policy", "same-origin")
			self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
		for name, value in dict(headers).items():
			self.send_header(name, value)
		if length is None:
			self.send_header("Connection", "close")
			self.close_connection = True
		else:
			self.send_header("Content-Length", str(length))
		self.end_headers()

	def do_POST(self):
		body = self.rfile.read(int(self.headers["Content-Length"])).decode("utf-8")
		self.answer(204)
		self.server.posted(self.path, body)

	def do_GET(self):
		host = self.server
		path = urllib.parse.urlsplit(self.path).path.lstrip("/") or "index.html"
		name = path.rsplit("/", 1)[-1]
		data = host.file(path)
		fault = host.fault(name)
		headers = {"Content-Type": web_run.TYPES.get(Path(name).suffix, "application/octet-stream"),
				   "Cache-Control": host.cache_control if path.startswith("Build/") else "no-cache"}
		if data is None or fault.kind == "status":
			status = 404 if data is None else fault.at
			host.asked(Request(name, 0, status))
			self.answer(status, headers)
			return
		if fault.kind == "short":
			data = data[:fault.at]
		ranges = host.ranges and name not in host.encoded
		if name in host.encoded or name in host.sliced:
			data = gzip.compress(data)
			headers["Content-Encoding"] = "gzip"
		wanted = re.fullmatch(r"bytes=(\d+)-", self.headers.get("Range", "")) if ranges else None
		start = int(wanted[1]) if wanted else 0
		if start >= len(data):
			host.asked(Request(name, start, 416))
			self.answer(416, headers | {"Content-Range": f"bytes */{len(data)}"})
			return
		if ranges:
			headers["Accept-Ranges"] = "bytes"
		if wanted:
			headers["Content-Range"] = f"bytes {start}-{len(data) - 1}/{len(data)}"
		status = 206 if wanted else 200
		end = fault.at if fault.kind in ("broken", "ended", "stalled") else len(data)
		host.asked(Request(name, start, status))
		self.answer(status, headers, None if fault.kind in ("ended", "unsized") else len(data) - start)
		slow = fault.kind in ("trickle", "unsized")
		step = TRICKLE if slow else len(data)
		with contextlib.suppress(ConnectionError):
			for at in range(start, end, step):
				self.wfile.write(data[at:min(end, at + step)])
				self.wfile.flush()
				if name in (PACKAGE_NAME, MODULE_NAME):
					host.sent(self.decoded(headers, data[at:min(end, at + step)], at))
				if slow:
					time.sleep(0.02)
			if fault.kind == "broken":
				host.wait_until_read()
			if fault.kind == "stalled":
				host.over.wait(fault.seconds)
				self.wfile.write(data[end:])
		self.close_connection = self.close_connection or fault.kind == "broken"


class Host(http.server.ThreadingHTTPServer):
	daemon_threads = True

	def __init__(self, pages=None, faults=None, ranges=True, isolated=True, encoded=(), sliced=(),
				 cache_control="public, max-age=31536000, immutable"):
		super().__init__(("127.0.0.1", 0), Answer)
		self.pages = list(pages or [page()])
		self.faults = {name: list(rules) for name, rules in (faults or {}).items()}
		self.ranges, self.isolated, self.encoded, self.sliced, self.cache_control = ranges, isolated, encoded, sliced, cache_control
		self.requests, self.lines = [], []
		self.unread = 0
		self.changed = threading.Condition()
		self.over = threading.Event()
		self.files = {f"{FOLDER}/{PACKAGE_NAME}": PACKAGE, f"{FOLDER}/{MODULE_NAME}": MODULE, f"{FOLDER}/{SCRIPT_NAME}": GAME.encode("utf-8"),
					  f"{FOLDER}/ShalltearLoader.js": loader(), "isolation.js": (TEMPLATES / "isolation.js").read_bytes()}
		threading.Thread(target=self.serve_forever, args=(0.05,), daemon=True).start()

	def handle_error(self, request, client_address):
		if not isinstance(sys.exc_info()[1], ConnectionError):
			super().handle_error(request, client_address)

	def file(self, path):
		if path == "index.html":
			return self.pages.pop(0) if len(self.pages) > 1 else self.pages[0]
		return self.files.get(path)

	def fault(self, name):
		rules = self.faults.get(name)
		return rules.pop(0) if rules else Fault("none")

	def asked(self, request):
		with self.changed:
			self.requests.append(request)

	def sent(self, size):
		with self.changed:
			self.unread += size

	def wait_until_read(self):
		with self.changed:
			self.changed.wait_for(lambda: self.unread <= 0, 10)

	def posted(self, path, body):
		with self.changed:
			if path == "/read":
				self.unread -= int(body)
			else:
				self.lines.append("exit" if path == "/exit" else body)
			self.changed.notify_all()

	def wait_for(self, prefix):
		with self.changed:
			return self.changed.wait_for(lambda: any(line.startswith(prefix) for line in self.lines), TIMEOUT)

	def close(self):
		self.over.set()
		self.shutdown()
		self.server_close()


class Visit:

	def __init__(self, host):
		self.requests, self.lines = list(host.requests), list(host.lines)

	def asked(self, name):
		return [(request.start, request.status) for request in self.requests if request.name == name]

	def of(self, word):
		return [line[len(word) + 1:] for line in self.lines if line.split(" ")[0] == word]

	def __str__(self):
		return "\n".join([str(tuple(request)) for request in self.requests] + self.lines)


def setUpModule():
	global BROWSER
	if BROWSER is None:
		chrome = web_run.fetched_chrome()
		if chrome is None:
			raise unittest.SkipTest(f"Chrome for Testing isn't fetched. Run {web_run.FETCH_HINT}")
		BROWSER = [str(chrome)], "chromium"


class LoaderTest(unittest.TestCase):

	def visit(self, until="exit", linger=0, query=None, **options):
		host = Host(**options)
		profile = Path(tempfile.mkdtemp())
		command, kind = BROWSER
		web_run.prepare_profile(kind, profile)
		url = f"http://127.0.0.1:{host.server_address[1]}/index.html?" + urllib.parse.urlencode(query or {})
		process = web_run.start_browser(web_run.launch_command(command, kind, profile, url, False), False, "")
		try:
			ended = host.wait_for(until)
			time.sleep(linger)
		finally:
			web_run.end_browser(process, profile)
			host.close()
			shutil.rmtree(profile, ignore_errors=True)
		visit = Visit(host)
		self.assertTrue(ended, visit)
		return visit

	def started(self, visit, visits=1, cards=()):
		self.assertEqual([line for line in visit.lines if line.startswith("started")], [STARTED] * visits, visit)
		self.assertEqual(visit.of("card"), list(cards), visit)
		self.assertEqual(visit.of("unhandled"), [], visit)

	def test_a_returning_visit_asks_for_no_content(self):
		visit = self.visit(query={"visits": 2, "stored": "aa:5,aa:5"})
		self.started(visit, visits=2)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200)], visit)

	def test_new_content_replaces_the_stored_parts(self):
		self.started(self.visit(pages=[page(), page(content="cc")], query={"visits": 2, "stored": "aa:5,cc:5"}), visits=2)

	def test_a_no_store_answer_stores_nothing(self):
		self.started(self.visit(cache_control="no-store", query={"stored": "none"}))

	def test_caching_off_stores_nothing(self):
		self.started(self.visit(pages=[page(), page(caching=False)], query={"visits": 2, "stored": "aa:5,none"}), visits=2)

	def test_a_broken_download_asks_for_the_rest(self):
		for name in (PACKAGE_NAME, MODULE_NAME):
			with self.subTest(name):
				visit = self.visit(faults={name: [Fault("broken", 150_000), Fault("broken", 180_000)]})
				self.started(visit)
				self.assertEqual(visit.asked(name), [(0, 200), (150_000, 206), (180_000, 206)], visit)
				bars = [int(bar) for bar in visit.of("bars")[0].split()]
				self.assertEqual(bars, sorted(bars), visit)

	def test_a_host_without_ranges_sends_a_broken_download_again(self):
		visit = self.visit(ranges=False, faults={PACKAGE_NAME: [Fault("broken", 150_000)]})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (0, 200)], visit)

	def test_a_break_behind_the_isolation_worker_asks_for_the_rest(self):
		visit = self.visit(isolated=False, faults={PACKAGE_NAME: [Fault("broken", 150_000)]})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (150_000, 206)], visit)

	def test_an_early_end_with_no_error_asks_for_the_rest(self):
		for name in (PACKAGE_NAME, MODULE_NAME):
			with self.subTest(name):
				visit = self.visit(query={"cut": 80_000, "file": name})
				self.started(visit)
				self.assertEqual(visit.asked(name), [(0, 200), (80_000, 206), (160_000, 206)], visit)

	def test_an_early_end_with_no_length_asks_for_the_whole_file(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("ended", 150_000)]})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (0, 200)], visit)

	def test_a_stall_asks_for_the_rest(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("stalled", 150_000)]})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (150_000, 206)], visit)

	def test_a_stall_without_ranges_shows_the_card_until_bytes_resume(self):
		visit = self.visit(ranges=False, faults={PACKAGE_NAME: [Fault("stalled", 150_000, 3.4 * STALL / 1000)]})
		self.started(visit, cards=["The download stalled.", ""])
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200)], visit)

	def test_retry_on_a_stall_asks_again_in_the_same_page(self):
		visit = self.visit(ranges=False, faults={PACKAGE_NAME: [Fault("stalled", 150_000)]}, query={"press": 1})
		self.started(visit, cards=["The download stalled.", ""])
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (0, 200)], visit)
		self.assertEqual(visit.of("visit"), ["1"], visit)

	def test_a_reloaded_page_asks_for_the_missing_parts(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("stalled", 200_000)]}, query={"reload": "aa:3"})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (3 * PART, 206)], visit)

	def test_a_wrong_answer_in_the_http_cache_is_replaced(self):
		for name, fault in ((PACKAGE_NAME, Fault("status", 404)), (PACKAGE_NAME, Fault("short", 100_000)), (MODULE_NAME, Fault("status", 404))):
			with self.subTest(name, fault=fault):
				visit = self.visit(faults={name: [fault]}, query={"visits": 2, "stored": "aa:5,aa:5"})
				self.started(visit, visits=2)
				self.assertEqual([start for start, _ in visit.asked(name)], [0, 0], visit)

	def test_a_missing_or_wrong_file_offers_retry(self):
		missing, short = Fault("status", 404), Fault("short", 100_000)
		for fault, encoded, reason in ((missing, (), "404"), (short, (), f"100000 of {len(PACKAGE)} B"),
									   (short, (PACKAGE_NAME,), f"100000 of {len(PACKAGE)} B")):
			with self.subTest(reason, encoded=encoded):
				visit = self.visit(until="card", linger=0.5, faults={PACKAGE_NAME: [fault] * FOREVER}, encoded=encoded)
				self.assertEqual(visit.of("card"), [f"The download failed ({reason})."], visit)
				self.assertEqual(len(visit.asked(PACKAGE_NAME)), 2, visit)

	def test_retry_after_a_failure_loads_the_page_again(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("status", 404)] * 2}, query={"press": 1})
		self.started(visit, cards=["The download failed (404)."])
		self.assertEqual(visit.of("visit"), ["1", "2"], visit)

	def test_a_download_that_always_breaks_ends_in_the_card(self):
		visit = self.visit(until="card", linger=0.5, ranges=False,
						   faults={PACKAGE_NAME: [Fault("broken", 250_000)] * FOREVER, MODULE_NAME: [Fault("trickle")]})
		self.assertEqual(len(visit.of("card")), 1, visit)
		self.assertRegex(visit.of("card")[0], r"^The download failed \(.+\)\.$", visit)
		self.assertEqual(len(visit.asked(PACKAGE_NAME)), 3, visit)

	def test_a_host_down_for_a_while_needs_no_retry(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("status", 503)] * 40})
		self.started(visit, cards=["The download failed (503).", ""])

	def test_a_busy_host_is_asked_again(self):
		visit = self.visit(faults={PACKAGE_NAME: [Fault("status", status) for status in (503, 429, 503)]})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 503), (0, 429), (0, 503), (0, 200)], visit)

	def test_an_encoded_download_goes_on_after_a_break(self):
		for name in (PACKAGE_NAME, MODULE_NAME):
			for how in ("encoded", "sliced"):
				with self.subTest(name, how=how):
					visit = self.visit(faults={name: [Fault("broken", 150_000)]}, **{how: (name,)})
					self.started(visit)
					self.assertGreaterEqual(len(visit.asked(name)), 2, visit)

	def test_a_broken_game_script_loads_again(self):
		visit = self.visit(faults={SCRIPT_NAME: [Fault("broken", 100), Fault("status", 404)]})
		self.started(visit)
		self.assertEqual(visit.asked(SCRIPT_NAME)[:3], [(0, 200), (0, 404), (0, 200)], visit)

	def test_the_game_starts_without_storage(self):
		for query in ({"refused": 1}, {"room": 2}):
			with self.subTest(query):
				visit = self.visit(faults={PACKAGE_NAME: [Fault("broken", 150_000)]}, query=query)
				self.started(visit)
				self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200), (150_000, 206)], visit)

	def test_a_part_stored_late_replaces_no_new_part(self):
		visit = self.visit(ranges=False, faults={PACKAGE_NAME: [Fault("broken", 200_000), Fault("unsized"), Fault("unsized")]}, query={"slow": 150})
		self.started(visit)
		self.assertEqual(visit.asked(PACKAGE_NAME), [(0, 200)] * 3, visit)

	def test_a_slow_compile_shows_no_card(self):
		self.started(self.visit(query={"compile": 3 * STALL}))


if __name__ == "__main__":
	parser = argparse.ArgumentParser(add_help=False)
	parser.add_argument("--browser")
	arguments, rest = parser.parse_known_args()
	if arguments.browser:
		BROWSER = web_run.find_browser(arguments.browser)
	unittest.main(argv=[sys.argv[0]] + rest)
