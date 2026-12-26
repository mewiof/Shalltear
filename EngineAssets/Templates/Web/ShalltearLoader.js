"use strict";
(async () => {
	const loader = document.currentScript;
	const config = loader.dataset;
	const folder = new URL(".", loader.src);
	const ELEMENTS = ["shalltear-progress", "shalltear-error", "shalltear-not-supported", "shalltear-ended"];
	const RELOADED = "shalltear-isolation-reload";
	const STORE = "shalltear-content";
	const PART_BYTES = 8388608;
	const STALLED = "The download stalled.";
	const STALL_MILLISECONDS = 10000;
	const PAUSE_MILLISECONDS = 250;
	const LONGEST_PAUSE_MILLISECONDS = 8000;

	function show(id, text) {
		for (const name of ELEMENTS) {
			const element = document.getElementById(name);
			if (element) {
				element.hidden = name !== id;
			}
		}
		for (const slot of document.getElementById(id)?.querySelectorAll("[data-shalltear-text]") ?? []) {
			if (slot.textContent !== text) {
				slot.textContent = text;
			}
		}
	}

	const forwarding = new URLSearchParams(location.search).get("log") === "1";
	function report(path, text) {
		if (forwarding) {
			fetch(path, { method: "POST", body: text }).catch(() => {});
		}
	}

	function unsupported(message) {
		show("shalltear-not-supported", message);
		report("/abort", message);
	}

	function refuse(what) {
		unsupported(`This browser can't run the game (${what} is missing). Use ${config.floor} (or newer).`);
	}

	function retry(message, action = () => location.reload()) {
		show("shalltear-error", message);
		report("/log", message);
		for (const button of document.querySelectorAll("#shalltear-error [data-shalltear-retry]")) {
			button.hidden = false;
			button.onclick = action;
		}
	}

	if (!self.crossOriginIsolated) {
		if (config.isolation === "1" && navigator.serviceWorker && !sessionStorage.getItem(RELOADED)) {
			try {
				await navigator.serviceWorker.register("isolation.js");
				await navigator.serviceWorker.ready;
				sessionStorage.setItem(RELOADED, "1");
				location.reload();
				return;
			} catch (error) {
				console.warn(`the isolation worker didn't start (${error})`);
			}
		}
		unsupported(
			"This page isn't cross-origin isolated. The server must send the Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy headers.");
		return;
	}
	sessionStorage.removeItem(RELOADED);

	if (!navigator.gpu) {
		refuse("WebGPU");
		return;
	}
	const adapter = await navigator.gpu.requestAdapter().catch(() => null);
	if (!adapter) {
		refuse("a WebGPU adapter");
		return;
	}
	if (typeof WebAssembly.Suspending !== "function") {
		refuse("WebAssembly stack switching");
		return;
	}

	const families = (config.families ?? "").split(" ").filter((family) => family);
	let packageName = "Content.slpak";
	if (families.length > 0) {
		const readable = families.filter((family) => adapter.features.has(family === "Mobile" ? "texture-compression-astc" : "texture-compression-bc"));
		if (readable.length === 0) {
			unsupported("This device's GPU can't read the game's texture formats.");
			return;
		}
		packageName = `Content.${readable[0]}.slpak`;
	}

	const files = new Map((config.files ?? "").split(" ").filter((entry) => entry).map((entry) => {
		const [name, size, hash] = entry.split(":");
		return [name, { size: Number(size), hash }];
	}));
	const packageFile = files.get(packageName);
	// Cache Storage keys only, never fetched
	const storedFolder = new URL("../content/", folder).href;
	const storedPackage = `${storedFolder}${packageFile.hash}/${packageName}?`;
	const partCount = Math.ceil(packageFile.size / PART_BYTES);
	const partKey = (index) => `${storedPackage}${index}`;
	const partSize = (index) => Math.min(PART_BYTES, packageFile.size - index * PART_BYTES);
	const caching = config.caching === "1" && "caches" in self;

	async function prune(kept) {
		try {
			if (await caches.has(STORE)) {
				const cache = await caches.open(STORE);
				for (const request of await cache.keys()) {
					if (request.url.startsWith(storedFolder) && !(kept && request.url.startsWith(kept))) {
						await cache.delete(request);
					}
				}
			}
		} catch (error) {
			console.info(`couldn't remove stored content (${error})`);
		}
	}

	async function readStored() {
		try {
			const cache = await caches.open(STORE);
			const found = await Promise.all(Array.from({ length: partCount }, async (_, index) => (await cache.match(partKey(index)))?.blob()));
			const missing = found.findIndex((part, index) => part?.size !== partSize(index));
			return { cache, parts: missing < 0 ? found : found.slice(0, missing) };
		} catch (error) {
			console.info(`couldn't read stored content (${error})`);
			return null;
		}
	}

	const downloads = [`${config.module}.wasm`, packageName, `${config.module}.js`].map((name) => (
		{ name, size: files.get(name)?.size ?? 0, received: 0, open: false, ranges: false, tries: 0, trouble: "", again() {} }));
	const [moduleDownload, contentDownload, scriptDownload] = downloads;
	let failed = false;
	let stalls = 0;
	let stallTimer = 0;

	function watch() {
		clearTimeout(stallTimer);
		if (!failed && downloads.some((download) => download.open)) {
			stallTimer = setTimeout(stalled, STALL_MILLISECONDS * 2 ** Math.max(0, stalls - 1));
		}
	}

	function stalled() {
		stalls += 1;
		if (stalls > 1) {
			retry(downloads.find((download) => download.trouble)?.trouble ?? STALLED, () => {
				progress();
				downloads.forEach((download) => download.again());
			});
		}
		watch();
		downloads.filter((download) => download.ranges).forEach((download) => download.again());
	}

	function progress() {
		stalls = 0;
		watch();
		if (!failed) {
			const sum = (key) => downloads.reduce((total, download) => total + download[key], 0);
			show("shalltear-progress", `${Math.min(100, Math.floor((100 * sum("received")) / sum("size")))}%`);
		}
	}

	function fail(message) {
		if (!failed) {
			failed = true;
			clearTimeout(stallTimer);
			retry(message);
		}
		return message;
	}

	async function complete(download, ask) {
		download.open = true;
		watch();
		while (download.open) {
			const request = new AbortController();
			download.again = () => request.abort();
			try {
				await ask(request.signal);
				download.open = false;
				download.trouble = "";
				progress();
			} catch (error) {
				if (failed) {
					throw error;
				}
				if (!request.signal.aborted) {
					request.abort();
					download.trouble = `The download failed (${error}).`;
					await new Promise((done) => {
						download.again = done;
						setTimeout(done, Math.min(PAUSE_MILLISECONDS * 2 ** download.tries, LONGEST_PAUSE_MILLISECONDS));
					});
					download.tries += 1;
				}
			}
		}
	}

	function fetchRest(download, { position = 0, answered, write, restart }) {
		const exact = download === contentDownload;
		let first = position === 0;
		let known = true;
		let encoded = false;
		let ended = 0;
		let wasted = 0;
		return complete(download, async (signal) => {
			if (wasted >= download.size) {
				throw fail(download.trouble || STALLED);
			}
			if (!known) {
				wasted += position;
				position = 0;
				restart();
			}
			// HTTP cache may have a cut file or 404 for a year
			const options = { signal, cache: first ? "default" : position > 0 ? "no-store" : "reload" };
			first = false;
			const wrong = (problem) => (options.cache === "default" ? problem : fail(`The download failed (${problem}).`));
			// host may slice its encoded copy (a slice doesn't decode)
			if (position > 0 && (!encoded || download.tries % 2 === 0)) {
				options.headers = { Range: `bytes=${position}-` };
			}
			const response = await fetch(new URL(download.name, folder), options);
			if (response.ok) {
				encoded = response.headers.has("Content-Encoding");
				const range = response.status === 206 ? /^bytes (\d+)-\d+\/(\d+)$/.exec(response.headers.get("Content-Range")) : null;
				const start = Number(range?.[1] ?? 0);
				if (start > position || (response.status === 206 && (!range || encoded))) {
					throw "unusable range";
				}
				const size = Number(range?.[2] ?? (encoded ? 0 : response.headers.get("Content-Length")));
				if (exact && size > 0 && size !== download.size) {
					throw wrong(`${size} of ${download.size} B`);
				}
				// answer with no size may be another file (never joined)
				known = !exact || size > 0;
				if (!known && position > 0) {
					throw "no size";
				}
				download.received = start;
				download.ranges = response.status === 206 || response.headers.get("Accept-Ranges") === "bytes";
				answered(response, known);
				const reader = response.body.getReader();
				for (;;) {
					const { done, value } = await reader.read();
					if (done) {
						break;
					}
					const unseen = value.subarray(position - download.received);
					download.received += value.byteLength;
					wasted += value.byteLength - unseen.byteLength;
					if (unseen.byteLength > 0) {
						write(unseen);
						position = download.received;
						download.tries = 0;
						download.trouble = "";
					}
					progress();
				}
				// HTTP/2 answer may be cut with no error (Content-Length or not)
				if (position < download.size && position !== ended) {
					ended = position;
					throw `${position} of ${download.size} B`;
				}
			} else if (response.status < 500 && ![408, 416, 425, 429].includes(response.status)) {
				throw wrong(response.status);
			} else if (response.status !== 416) {
				throw response.status;
			}
			if (exact && position !== download.size) {
				throw wrong(`${position} of ${download.size} B`);
			}
		});
	}

	function streamOf(download, answered) {
		return new ReadableStream({
			start(controller) {
				fetchRest(download, {
					answered,
					write: (chunk) => controller.enqueue(chunk),
					restart() {
						throw fail(download.trouble || STALLED);
					},
				}).then(() => controller.close(), (error) => controller.error(error));
			},
		});
	}

	async function receiveParts({ cache, parts }) {
		contentDownload.received = parts.reduce((total, part) => total + part.size, 0);
		if (parts.length === partCount) {
			return new Blob(parts);
		}
		let chunks = [];
		let length = 0;
		let storable = false;
		let known = false;
		let stores = prune(storedPackage);
		const store = (part, index) => {
			stores = stores.then(async () => {
				if (storable) {
					await cache.put(partKey(index), new Response(part));
					// stored copy is on disk, not in memory
					const copy = await (await cache.match(partKey(index))).blob();
					if (parts[index] === part) {
						parts[index] = copy;
					}
				}
			}).catch((error) => {
				storable = false;
				console.info(`couldn't store content (${error})`);
			});
		};
		await fetchRest(contentDownload, {
			position: contentDownload.received,
			answered(response, sized) {
				storable = !/no-store/i.test(response.headers.get("Cache-Control") ?? "");
				known = sized;
			},
			write(chunk) {
				for (let left = chunk; left.byteLength > 0;) {
					const room = partSize(parts.length) - length;
					const piece = room > 0 ? left.subarray(0, room) : left;
					chunks.push(piece);
					length += piece.byteLength;
					left = left.subarray(piece.byteLength);
					if (piece.byteLength === room) {
						const part = new Blob(chunks);
						const index = parts.push(part) - 1;
						if (known) {
							store(part, index);
						}
						chunks = [];
						length = 0;
					}
				}
			},
			restart() {
				parts.length = 0;
				chunks = [];
				length = 0;
			},
		});
		if (!known) {
			parts.forEach(store);
		}
		return new Blob(parts);
	}

	async function loadContent() {
		const stored = caching ? await readStored() : null;
		return stored ? receiveParts(stored) : new Response(streamOf(contentDownload, () => {})).blob();
	}

	if (!caching && "caches" in self) {
		prune(null);
	}
	let compiled;
	let blob;
	try {
		[compiled, blob] = await Promise.all([
			WebAssembly.compileStreaming(new Response(streamOf(moduleDownload, (response) => {
				const type = response.headers.get("Content-Type") ?? "";
				if (!type.startsWith("application/wasm")) {
					console.info(`the server sent ${moduleDownload.name} as '${type}' (streaming compile needs application/wasm)`);
				}
			}), { headers: { "Content-Type": "application/wasm" } })),
			loadContent(),
		]);
	} catch (error) {
		fail(`The download failed (${error}).`);
		return;
	}
	await complete(scriptDownload, async () => {
		const url = new URL(scriptDownload.name, folder).href;
		// a 2nd tag would wait for the 1st one's request
		scriptDownload.again = () => location.reload();
		if (scriptDownload.tries > 0) {
			await (await fetch(url, { cache: "reload" })).blob();
		}
		await new Promise((done, broken) => {
			const script = document.createElement("script");
			script.src = url;
			script.onload = () => (self.ShalltearModule ? done() : broken("the game's script"));
			script.onerror = () => broken("the game's script");
			document.body.appendChild(script);
		});
	});
	ShalltearModule({
		canvas: document.getElementById("canvas"),
		shalltearContent: { "Data/Content.slpak": blob },
		instantiateWasm(imports, receive) {
			WebAssembly.instantiate(compiled, imports).then((instance) => receive(instance, compiled),
				(error) => show("shalltear-error", `The game's module didn't start (${error}).`));
			return {};
		},
	});
})();
