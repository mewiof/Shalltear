addToLibrary({
	ShalltearTestsListThreads__proxy: "sync",
	ShalltearTestsListThreads__deps: ["$PThread", "$setValue"],
	ShalltearTestsListThreads: (out, capacity) => {
		const threads = Object.keys(PThread.pthreads);
		threads.slice(0, capacity).forEach((thread, index) => setValue(out + index * 4, Number(thread), "i32"));
		return threads.length;
	},

	ShalltearTestsPostRecord__proxy: "sync",
	ShalltearTestsPostRecord: (kind, first, second) => Module["shalltearPage"].post({ kind, values: [first, second] }),

	ShalltearTestsPostValues__proxy: "sync",
	ShalltearTestsPostValues: (kind, first, second, third, fourth) => Module["shalltearPage"].post({ kind, values: [first, second, third, fourth] }),

	ShalltearTestsPostScaled__proxy: "sync",
	ShalltearTestsPostScaled: (kind, first, second, axis) => Module["shalltearPage"].post({ kind, values: [first, second], axes: [axis] }),

	ShalltearTestsLeavePage__proxy: "async",
	ShalltearTestsLeavePage: (answer) => {
		const event = new Event("beforeunload", { cancelable: true });
		window.dispatchEvent(event);
		Atomics.store(new Int32Array(wasmMemory.buffer), answer >> 2, event.defaultPrevented ? 2 : 1);
	},

	ShalltearTestsRepostSize__proxy: "sync",
	ShalltearTestsRepostSize: () => Module["shalltearPage"].postSize(),

	ShalltearTestsAudioState__proxy: "sync",
	ShalltearTestsAudioState: () => ["suspended", "running", "closed"].indexOf(Module["shalltearPage"].audioContext()?.state) + 1,

	ShalltearTestsAudioSuspend__proxy: "sync",
	ShalltearTestsAudioSuspend: () => {
		Module["shalltearPage"].audioContext()?.suspend();
	},

	ShalltearTestsOrigin__proxy: "sync",
	ShalltearTestsOrigin__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsOrigin: (buffer, size) => {
		stringToUTF8(location.origin, buffer, size);
		return lengthBytesUTF8(location.origin);
	},

	ShalltearTestsRepostFocus__proxy: "sync",
	ShalltearTestsRepostFocus: () => Module["shalltearPage"].postFocus(),

	ShalltearTestsMeasureRefresh__proxy: "sync",
	ShalltearTestsMeasureRefresh: () => Module["shalltearPage"].measureRefresh(),

	ShalltearTestsCanvasPresents__proxy: "sync",
	ShalltearTestsCanvasPresents: () => Module["shalltearCanvasPresents"] ?? 0,

	ShalltearTestsSnapRate__proxy: "sync",
	ShalltearTestsSnapRate: (rate) => Module["shalltearPage"].snapRate(rate),

	$shalltearTestsFrames: null,
	ShalltearTestsHoldFrames__deps: ["$shalltearTestsFrames"],
	ShalltearTestsHoldFrames: (hold) => {
		shalltearTestsFrames ??= self.requestAnimationFrame;
		self.requestAnimationFrame = hold ? () => 0 : shalltearTestsFrames;
	},

	$shalltearTestsSubmits: null,
	ShalltearTestsCountSubmits__deps: ["$shalltearTestsSubmits"],
	ShalltearTestsCountSubmits: () => {
		if (!shalltearTestsSubmits) {
			shalltearTestsSubmits = { count: 0 };
			const submit = GPUQueue.prototype.submit;
			GPUQueue.prototype.submit = function (buffers) {
				shalltearTestsSubmits.count += 1;
				return submit.call(this, buffers);
			};
		}
		const count = shalltearTestsSubmits.count;
		shalltearTestsSubmits.count = 0;
		return count;
	},

	ShalltearTestsSaveFile__deps: ["$UTF8ToString"],
	ShalltearTestsSaveFile: (name, bytes, size) => {
		const request = new XMLHttpRequest();
		request.open("POST", `/file/${encodeURIComponent(UTF8ToString(name))}`, false);
		try {
			request.send(new Uint8Array(wasmMemory.buffer, bytes, size).slice());
		} catch {
			return 0;
		}
		return request.status === 204 ? 1 : 0;
	},

	ShalltearTestsPostLater__proxy: "sync",
	ShalltearTestsPostLater: (kind, first, delay) => {
		setTimeout(() => Module["shalltearPage"].post({ kind, values: [first] }), delay);
	},

	ShalltearTestsPostMoves__proxy: "sync",
	ShalltearTestsPostMoves: (moveKind, otherKind, moves, otherEvery) => {
		let others = 0;
		for (let move = 0; move < moves; ++move) {
			Module["shalltearPage"].post({ kind: moveKind, values: [move], axes: [0, 1, 0] });
			if ((move + 1) % otherEvery === 0) {
				Module["shalltearPage"].post({ kind: otherKind, values: [others++] });
			}
		}
		return others;
	},

	ShalltearTestsPending__proxy: "sync",
	ShalltearTestsPending: () => Module["shalltearPage"].pending(),

	ShalltearTestsCheckLayout__proxy: "sync",
	ShalltearTestsCheckLayout__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsCheckLayout: (version, recordBytes, capacity, buffer, size) => {
		const problem = Module["shalltearPage"].check({ version, recordBytes, capacity });
		stringToUTF8(problem, buffer, size);
		return lengthBytesUTF8(problem);
	},

	ShalltearTestsPageLanguage__proxy: "sync",
	ShalltearTestsPageLanguage__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsPageLanguage: (buffer, size) => {
		const language = navigator.languages?.[0] ?? navigator.language ?? "";
		stringToUTF8(language, buffer, size);
		return lengthBytesUTF8(language);
	},

	ShalltearTestsLastConsoleLine__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsLastConsoleLine: (buffer, size) => {
		const lines = Module["shalltearConsole"] ?? [];
		const last = lines[lines.length - 1] ?? "";
		stringToUTF8(last, buffer, size);
		return lengthBytesUTF8(last);
	},

	ShalltearTestsAddContent__proxy: "sync",
	ShalltearTestsAddContent__deps: ["$UTF8ToString"],
	ShalltearTestsAddContent: (path, bytes, size) => {
		(Module["shalltearContent"] ??= {})[UTF8ToString(path)] = new Blob([new Uint8Array(wasmMemory.buffer, bytes, size).slice()]);
	},

	ShalltearTestsRemoveContent__proxy: "sync",
	ShalltearTestsRemoveContent__deps: ["$UTF8ToString"],
	ShalltearTestsRemoveContent: (path) => {
		delete Module["shalltearContent"]?.[UTF8ToString(path)];
	},

	$shalltearTestsReads: null,
	ShalltearTestsPeakReads__proxy: "sync",
	ShalltearTestsPeakReads__deps: ["$shalltearTestsReads"],
	ShalltearTestsPeakReads: () => {
		if (!shalltearTestsReads) {
			shalltearTestsReads = { open: 0, peak: 0 };
			const read = Blob.prototype.arrayBuffer;
			Blob.prototype.arrayBuffer = function () {
				shalltearTestsReads.open += 1;
				shalltearTestsReads.peak = Math.max(shalltearTestsReads.peak, shalltearTestsReads.open);
				return read.call(this).finally(() => {
					shalltearTestsReads.open -= 1;
				});
			};
		}
		const peak = shalltearTestsReads.peak;
		shalltearTestsReads.peak = 0;
		return peak;
	},

	$shalltearTestsThreadBlobs: null,
	ShalltearTestsRefuseThreadBlobs__deps: ["$shalltearTestsThreadBlobs"],
	ShalltearTestsRefuseThreadBlobs: (refuse) => {
		shalltearTestsThreadBlobs ??= { request: self.XMLHttpRequest, slice: Blob.prototype.slice };
		const thrown = () => {
			throw new Error("a Blob on an engine thread");
		};
		self.XMLHttpRequest = refuse ? class { open() {} send() { thrown(); } } : shalltearTestsThreadBlobs.request;
		Blob.prototype.slice = refuse ? thrown : shalltearTestsThreadBlobs.slice;
	},

	ShalltearTestsWrittenBack__proxy: "sync",
	ShalltearTestsWrittenBack: () => Module["shalltearPage"].writtenBack(),

	ShalltearTestsReloaded__proxy: "sync",
	ShalltearTestsReloaded: () => (new URLSearchParams(location.search).get("reload") === "1" ? 1 : 0),

	$shalltearTestsStandIn: null,
	ShalltearTestsInstallStandIns__proxy: "sync",
	ShalltearTestsInstallStandIns__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsInstallStandIns: (refusals, missing) => {
		const state = { calls: [], refusals, fullscreen: null, lock: null, captures: 0, clipboard: "", saved: [] };
		const replace = (target, name, descriptor) => {
			state.saved.push([target, name, Object.getOwnPropertyDescriptor(target, name)]);
			Object.defineProperty(target, name, { configurable: true, writable: true, ...descriptor });
		};
		const allowed = (name) => {
			state.calls.push(name);
			if (state.refusals > 0) {
				state.refusals--;
				return false;
			}
			return true;
		};
		const refusal = () => Promise.reject(new DOMException("refused", "NotAllowedError"));
		replace(Element.prototype, "requestFullscreen", {
			value: function () {
				if (!allowed("requestFullscreen")) {
					return refusal();
				}
				state.fullscreen = this;
				document.dispatchEvent(new Event("fullscreenchange"));
				return Promise.resolve();
			},
		});
		replace(document, "exitFullscreen", {
			value: () => {
				state.calls.push("exitFullscreen");
				state.fullscreen = null;
				document.dispatchEvent(new Event("fullscreenchange"));
				return Promise.resolve();
			},
		});
		replace(Element.prototype, "requestPointerLock", {
			value: function () {
				if (!allowed("requestPointerLock")) {
					return refusal();
				}
				state.lock = this;
				document.dispatchEvent(new Event("pointerlockchange"));
				return Promise.resolve();
			},
		});
		replace(document, "exitPointerLock", {
			value: () => {
				state.calls.push("exitPointerLock");
				state.lock = null;
				document.dispatchEvent(new Event("pointerlockchange"));
			},
		});
		replace(Element.prototype, "setPointerCapture", {
			value: () => {
				state.captures++;
			},
		});
		Object.defineProperty(document, "fullscreenElement", { configurable: true, get: () => state.fullscreen });
		Object.defineProperty(document, "pointerLockElement", { configurable: true, get: () => state.lock });
		replace(navigator, "clipboard", {
			value: {
				writeText: (text) => {
					if (!allowed("writeText")) {
						return refusal();
					}
					state.clipboard = text;
					return Promise.resolve();
				},
				readText: () => {
					state.calls.push("readText");
					return Promise.resolve(state.clipboard);
				},
			},
		});
		replace(window, "open", {
			value: (url) => {
				state.calls.push(`open ${url}`);
				return {};
			},
		});
		if (missing) {
			replace(navigator, "vibrate", { value: undefined });
			replace(navigator, "wakeLock", { value: undefined });
			replace(self, "DeviceMotionEvent", { value: undefined });
		} else {
			replace(navigator, "vibrate", {
				value: (milliseconds) => {
					state.calls.push(`vibrate ${milliseconds}`);
					return true;
				},
			});
			replace(navigator, "wakeLock", {
				value: {
					request: () => {
						state.calls.push("wakeLock");
						return Promise.resolve({ release: () => Promise.resolve(), addEventListener: () => {} });
					},
				},
			});
		}
		shalltearTestsStandIn = state;
	},

	ShalltearTestsRemoveStandIns__proxy: "sync",
	ShalltearTestsRemoveStandIns__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsRemoveStandIns: () => {
		const state = shalltearTestsStandIn;
		if (!state) {
			return;
		}
		delete document.fullscreenElement;
		delete document.pointerLockElement;
		for (const [target, name, descriptor] of state.saved.reverse()) {
			if (descriptor) {
				Object.defineProperty(target, name, descriptor);
			} else {
				delete target[name];
			}
		}
		shalltearTestsStandIn = null;
	},

	ShalltearTestsSetClipboard__proxy: "sync",
	ShalltearTestsSetClipboard__deps: ["$shalltearTestsStandIn", "$UTF8ToString"],
	ShalltearTestsSetClipboard: (text) => {
		if (shalltearTestsStandIn) {
			shalltearTestsStandIn.clipboard = UTF8ToString(text);
		}
	},

	ShalltearTestsPressKey__proxy: "sync",
	ShalltearTestsPressKey: () => {
		const canvas = document.querySelector("#canvas");
		canvas.dispatchEvent(new KeyboardEvent("keydown", { key: "a", code: "KeyA", bubbles: true }));
		canvas.dispatchEvent(new KeyboardEvent("keyup", { key: "a", code: "KeyA", bubbles: true }));
	},

	ShalltearTestsTypeLater__proxy: "sync",
	ShalltearTestsTypeLater: (records, delay) => {
		setTimeout(() => {
			const canvas = document.querySelector("#canvas");
			for (let index = 0; index < records; ++index) {
				const letter = String.fromCharCode(65 + (Math.floor(index / 2) % 26));
				canvas.dispatchEvent(new KeyboardEvent(index % 2 === 0 ? "keydown" : "keyup", {
					key: letter.toLowerCase(), code: `Key${letter}`, bubbles: true, cancelable: true,
				}));
			}
		}, delay);
	},

	ShalltearTestsClick__proxy: "sync",
	ShalltearTestsClick: () => {
		const canvas = document.querySelector("#canvas");
		canvas.dispatchEvent(new PointerEvent("pointerdown", { pointerType: "mouse", bubbles: true }));
		canvas.dispatchEvent(new PointerEvent("pointerup", { pointerType: "mouse", bubbles: true }));
	},

	ShalltearTestsDispatchKey__proxy: "sync",
	ShalltearTestsDispatchKey__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchKey: (type, key, code, shift) => {
		document.querySelector("#canvas").dispatchEvent(new KeyboardEvent(UTF8ToString(type), {
			key: UTF8ToString(key), code: UTF8ToString(code), shiftKey: shift !== 0, bubbles: true, cancelable: true,
		}));
	},

	ShalltearTestsDispatchPointer__proxy: "sync",
	ShalltearTestsDispatchPointer__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchPointer: (type, pointerType, id, x, y, pressure) => {
		const canvas = document.querySelector("#canvas");
		const rect = canvas.getBoundingClientRect();
		const ratio = window.devicePixelRatio || 1;
		canvas.dispatchEvent(new PointerEvent(UTF8ToString(type), {
			pointerType: UTF8ToString(pointerType), pointerId: id, clientX: rect.left + (x + 0.25) / ratio, clientY: rect.top + (y + 0.25) / ratio,
			pressure, button: 0, bubbles: true,
		}));
	},

	ShalltearTestsDispatchMouse__proxy: "sync",
	ShalltearTestsDispatchMouse__deps: ["$UTF8ToString"],
	ShalltearTestsDispatchMouse: (type, button, buttons, outside) => {
		const canvas = document.querySelector("#canvas");
		const rect = canvas.getBoundingClientRect();
		const name = UTF8ToString(type);
		const Kind = name.startsWith("mouse") ? MouseEvent : PointerEvent;
		(outside ? document.body : canvas).dispatchEvent(new Kind(name, {
			pointerType: "mouse", pointerId: 1, clientX: rect.left + 10, clientY: rect.top + 10, button, buttons, bubbles: true,
		}));
	},

	ShalltearTestsCancelsDefault__proxy: "sync",
	ShalltearTestsCancelsDefault__deps: ["$UTF8ToString"],
	ShalltearTestsCancelsDefault: (type, button) => {
		const event = new MouseEvent(UTF8ToString(type), { button, bubbles: true, cancelable: true });
		return document.querySelector("#canvas").dispatchEvent(event) ? 0 : 1;
	},

	ShalltearTestsPointerCaptures__proxy: "sync",
	ShalltearTestsPointerCaptures__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsPointerCaptures: () => shalltearTestsStandIn?.captures ?? 0,

	ShalltearTestsReadDialog__proxy: "sync",
	ShalltearTestsReadDialog__deps: ["$stringToUTF8"],
	ShalltearTestsReadDialog: (buffer, size) => {
		const parts = [...(document.querySelector("dialog[open]")?.children ?? [])];
		stringToUTF8(parts.map((part) => part.textContent).join("|"), buffer, size);
		return document.querySelectorAll("dialog").length;
	},

	ShalltearTestsReadLoadingCard__proxy: "sync",
	ShalltearTestsReadLoadingCard__deps: ["$stringToUTF8"],
	ShalltearTestsReadLoadingCard: (buffer, size) => {
		let card = document.getElementById("shalltear-progress");
		if (!card) {
			card = document.createElement("div");
			card.id = "shalltear-progress";
			card.innerHTML = "<span data-shalltear-text></span>";
			document.body.append(card);
		}
		stringToUTF8(card.hidden ? "hidden" : card.textContent, buffer, size);
	},

	ShalltearTestsRemoveLoadingCard__proxy: "sync",
	ShalltearTestsRemoveLoadingCard: () => document.getElementById("shalltear-progress")?.remove(),

	ShalltearTestsCloseDialog__proxy: "sync",
	ShalltearTestsCloseDialog: () => document.querySelector("dialog[open] button")?.click(),

	$shalltearTestsPatchFile: (file) => {
		if (file.name.startsWith("unreadable")) {
			file.arrayBuffer = () => Promise.reject(new DOMException("unreadable", "NotReadableError"));
		}
		if (file.name.startsWith("slow")) {
			const bytes = file.arrayBuffer();
			file.arrayBuffer = () => new Promise((resolve) => setTimeout(() => resolve(bytes), 200));
		}
		return file;
	},

	ShalltearTestsDragFiles__proxy: "sync",
	ShalltearTestsDragFiles__deps: ["$shalltearTestsPatchFile", "$UTF8ToString", "$stringToUTF8"],
	ShalltearTestsDragFiles: (type, x, y, names, answer, size) => {
		const canvas = document.querySelector("#canvas");
		const rect = canvas.getBoundingClientRect();
		const ratio = window.devicePixelRatio || 1;
		const fileNamed = (name, index) => shalltearTestsPatchFile(new File([`${index} ${name}`], name));
		const entryOf = (name, children) => ({
			name, isFile: !children, isDirectory: !!children,
			file: (resolve) => resolve(fileNamed(name, 0)),
			createReader: () => {
				const lists = [...children.map((child) => [child]), []];
				return { readEntries: (resolve) => resolve(lists.shift()) };
			},
		});
		const folderNamed = (name) => entryOf(name, [entryOf("1.txt"), entryOf("Inner", [entryOf("2.txt")])]);
		const listed = UTF8ToString(names).split(",").filter((name) => name);
		const items = listed.filter((name) => name !== "nothing").map((name, index) => ({
			kind: "file", getAsFile: () => fileNamed(name, index),
			webkitGetAsEntry: () => (name.endsWith("/") ? folderNamed(name.slice(0, -1)) : null),
		}));
		const data = { types: listed.length > 0 ? ["Files"] : ["text/plain"], dropEffect: "unset", items };
		const event = new DragEvent(UTF8ToString(type), {
			clientX: rect.left + (x + 0.25) / ratio, clientY: rect.top + (y + 0.25) / ratio, bubbles: true, cancelable: true,
		});
		Object.defineProperty(event, "dataTransfer", { value: data });
		canvas.dispatchEvent(event);
		stringToUTF8(`${event.defaultPrevented} ${data.dropEffect}`, answer, size);
	},

	$shalltearTestsFileInput: null,
	ShalltearTestsInstallFileInput__proxy: "sync",
	ShalltearTestsInstallFileInput__deps: ["$shalltearTestsFileInput"],
	ShalltearTestsInstallFileInput: (active) => {
		const state = { input: null, download: "", inputClick: HTMLInputElement.prototype.click, anchorClick: HTMLAnchorElement.prototype.click };
		shalltearTestsFileInput = state;
		Object.defineProperty(navigator, "userActivation", { configurable: true, value: { isActive: active !== 0 } });
		HTMLInputElement.prototype.click = function () {
			state.input = this;
		};
		HTMLAnchorElement.prototype.click = function () {
			const name = this.download;
			fetch(this.href).then((file) => file.text()).then((text) => {
				state.download = `${name} ${text}`;
			});
		};
	},

	ShalltearTestsRemoveFileInput__proxy: "sync",
	ShalltearTestsRemoveFileInput__deps: ["$shalltearTestsFileInput"],
	ShalltearTestsRemoveFileInput: () => {
		delete navigator.userActivation;
		HTMLInputElement.prototype.click = shalltearTestsFileInput.inputClick;
		HTMLAnchorElement.prototype.click = shalltearTestsFileInput.anchorClick;
	},

	ShalltearTestsReadFileInput__proxy: "sync",
	ShalltearTestsReadFileInput__deps: ["$stringToUTF8"],
	ShalltearTestsReadFileInput: (buffer, size) => {
		const input = document.querySelector("input[type=file]");
		stringToUTF8(input ? input.accept + (input.multiple ? " multiple" : "") : "none", buffer, size);
	},

	ShalltearTestsChooseFiles__proxy: "sync",
	ShalltearTestsChooseFiles__deps: ["$shalltearTestsFileInput", "$shalltearTestsPatchFile", "$UTF8ToString"],
	ShalltearTestsChooseFiles: (names) => {
		const input = shalltearTestsFileInput.input;
		const files = new DataTransfer();
		for (const [index, name] of UTF8ToString(names).split(",").filter((part) => part).entries()) {
			files.items.add(new File([`${index} ${name}`], name));
		}
		for (const file of files.files) {
			shalltearTestsPatchFile(file);
		}
		input.files = files.files;
		input.dispatchEvent(new Event(files.files.length > 0 ? "change" : "cancel"));
	},

	ShalltearTestsReadDownload__proxy: "sync",
	ShalltearTestsReadDownload__deps: ["$shalltearTestsFileInput", "$stringToUTF8"],
	ShalltearTestsReadDownload: (buffer, size) => stringToUTF8(shalltearTestsFileInput.download, buffer, size),

	ShalltearTestsDispatchWheel__proxy: "sync",
	ShalltearTestsDispatchWheel: (mode, deltaY) => {
		document.querySelector("#canvas").dispatchEvent(new WheelEvent("wheel", { deltaMode: mode, deltaY, bubbles: true, cancelable: true }));
	},

	ShalltearTestsPostFull__proxy: "sync",
	ShalltearTestsPostFull: (kind, flags, values, axes) => {
		Module["shalltearPage"].post({
			kind, flags, values: Array.from(new Int32Array(wasmMemory.buffer, values, 6)), axes: Array.from(new Float32Array(wasmMemory.buffer, axes, 6)),
		});
	},

	ShalltearTestsFakePad__proxy: "sync",
	ShalltearTestsFakePad__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsFakePad: (standard) => {
		const state = shalltearTestsStandIn;
		const buttons = Array.from({ length: 17 }, (_, index) => ({ pressed: index === 0, value: index === 0 ? 1 : 0 }));
		const pad = { connected: true, mapping: standard ? "standard" : "", buttons, axes: [0.5, 0, 0, 0] };
		state.saved.push([navigator, "getGamepads", Object.getOwnPropertyDescriptor(navigator, "getGamepads")]);
		Object.defineProperty(navigator, "getGamepads", { configurable: true, writable: true, value: () => [pad, null, null, null] });
	},

	ShalltearTestsChurnPads__proxy: "async",
	ShalltearTestsChurnPads: (milliseconds) => {
		const slots = _ShalltearWebPadSlots() >>> 0;
		const sequence = new Int32Array(wasmMemory.buffer, slots, 1);
		const end = performance.now() + milliseconds;
		for (let pass = 1; performance.now() < end; ++pass) {
			Atomics.add(sequence, 0, 1);
			for (let index = 0; index < 4; ++index) {
				const base = slots + 4 + index * 92;
				new Uint32Array(wasmMemory.buffer, base, 2).fill(1);
				new Float32Array(wasmMemory.buffer, base + 8, 21).fill(pass);
			}
			Atomics.add(sequence, 0, 1);
			for (const pause = performance.now() + 0.05; performance.now() < pause;) {
				continue;
			}
		}
	},

	ShalltearTestsPaste__proxy: "sync",
	ShalltearTestsPaste__deps: ["$UTF8ToString"],
	ShalltearTestsPaste: (text) => {
		const data = new DataTransfer();
		data.setData("text/plain", UTF8ToString(text));
		document.dispatchEvent(new ClipboardEvent("paste", { clipboardData: data, dataType: "text/plain", data: UTF8ToString(text), bubbles: true }));
	},

	ShalltearTestsReleaseLock__proxy: "sync",
	ShalltearTestsReleaseLock__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsReleaseLock: () => {
		shalltearTestsStandIn.lock = null;
		document.dispatchEvent(new Event("pointerlockchange"));
	},

	ShalltearTestsLeaveFullscreen__proxy: "sync",
	ShalltearTestsLeaveFullscreen__deps: ["$shalltearTestsStandIn"],
	ShalltearTestsLeaveFullscreen: () => {
		shalltearTestsStandIn.fullscreen = null;
		document.dispatchEvent(new Event("fullscreenchange"));
	},

	ShalltearTestsCanvasCursor__proxy: "sync",
	ShalltearTestsCanvasCursor__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsCanvasCursor: (buffer, size) => {
		const cursor = document.querySelector("#canvas").style.cursor;
		stringToUTF8(cursor, buffer, size);
		return lengthBytesUTF8(cursor);
	},

	ShalltearTestsPageTitle__proxy: "sync",
	ShalltearTestsPageTitle__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsPageTitle: (buffer, size) => {
		stringToUTF8(document.title, buffer, size);
		return lengthBytesUTF8(document.title);
	},

	ShalltearTestsStandInCalls__proxy: "sync",
	ShalltearTestsStandInCalls__deps: ["$shalltearTestsStandIn", "$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsStandInCalls: (buffer, size) => {
		const calls = shalltearTestsStandIn?.calls.join(",") ?? "";
		stringToUTF8(calls, buffer, size);
		return lengthBytesUTF8(calls);
	},

	$shalltearTestsTextField: () => {
		const active = document.activeElement;
		return active && (active.tagName === "INPUT" || active.tagName === "TEXTAREA") ? active : null;
	},

	ShalltearTestsTextFocus__proxy: "sync",
	ShalltearTestsTextFocus__deps: ["$shalltearTestsTextField"],
	ShalltearTestsTextFocus: () => (shalltearTestsTextField() ? 1 : document.activeElement === document.querySelector("#canvas") ? 2 : 0),

	ShalltearTestsTextInfo__proxy: "sync",
	ShalltearTestsTextInfo__deps: ["$shalltearTestsTextField", "$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearTestsTextInfo: (buffer, size) => {
		const field = shalltearTestsTextField();
		const info = field ? `${field.tagName} ${field.type ?? ""} ${field.inputMode} ${field.selectionStart}:${field.selectionEnd} ${field.value}` : "";
		stringToUTF8(info, buffer, size);
		return lengthBytesUTF8(info);
	},

	ShalltearTestsTextType__proxy: "sync",
	ShalltearTestsTextType__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextType: (text, start, end) => {
		const field = shalltearTestsTextField();
		if (field) {
			field.value = UTF8ToString(text);
			field.setSelectionRange(start, end);
			field.dispatchEvent(new InputEvent("input", { inputType: "insertText", bubbles: true }));
		}
	},

	ShalltearTestsTextSelect__proxy: "sync",
	ShalltearTestsTextSelect__deps: ["$shalltearTestsTextField"],
	ShalltearTestsTextSelect: (start, end) => shalltearTestsTextField()?.setSelectionRange(start, end),

	ShalltearTestsTextCompose__proxy: "sync",
	ShalltearTestsTextCompose__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextCompose: (type, text, caret) => {
		const field = shalltearTestsTextField();
		if (field) {
			const name = UTF8ToString(type);
			if (name !== "compositionstart") {
				field.value = UTF8ToString(text);
				field.setSelectionRange(caret, caret);
			}
			field.dispatchEvent(new CompositionEvent(name, { data: UTF8ToString(text), bubbles: true }));
		}
	},

	ShalltearTestsTextKey__proxy: "sync",
	ShalltearTestsTextKey__deps: ["$shalltearTestsTextField", "$UTF8ToString"],
	ShalltearTestsTextKey: (type, key, code) => {
		shalltearTestsTextField()?.dispatchEvent(new KeyboardEvent(UTF8ToString(type), {
			key: UTF8ToString(key), code: UTF8ToString(code), bubbles: true, cancelable: true,
		}));
	},

	ShalltearTestsCanvasMouseDownKept__proxy: "sync",
	ShalltearTestsCanvasMouseDownKept: () =>
		(document.querySelector("#canvas").dispatchEvent(new MouseEvent("mousedown", { bubbles: true, cancelable: true })) ? 1 : 0),

	ShalltearTestsPagePrinted__proxy: "sync",
	ShalltearTestsPagePrinted__deps: ["$UTF8ToString"],
	ShalltearTestsPagePrinted: (text) => (Module["printed"] ?? []).includes(UTF8ToString(text)) ? 1 : 0,
});
