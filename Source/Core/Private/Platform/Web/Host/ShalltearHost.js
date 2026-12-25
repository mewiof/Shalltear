addToLibrary({
	ShalltearHostExecutablePath__proxy: "sync",
	ShalltearHostExecutablePath__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostExecutablePath: (buffer, capacity) => {
		stringToUTF8(thisProgram, buffer, capacity);
		return lengthBytesUTF8(thisProgram);
	},

	$shalltearWorkDone: null,
	// Chrome's rejection after a lost GPU process, unhandled by emdawnwebgpu
	ShalltearHostSettleWorkDone__deps: ["$shalltearWorkDone"],
	ShalltearHostSettleWorkDone: () => {
		const prototype = globalThis.GPUQueue?.prototype;
		if (!prototype || shalltearWorkDone) {
			return;
		}
		shalltearWorkDone = prototype.onSubmittedWorkDone;
		prototype.onSubmittedWorkDone = function () {
			return shalltearWorkDone.call(this).catch(() => {});
		};
	},

	ShalltearHostLanguage__deps: ["$stringToUTF8", "$lengthBytesUTF8"],
	ShalltearHostLanguage: (buffer, capacity) => {
		const language = navigator.languages?.[0] ?? navigator.language ?? "";
		stringToUTF8(language, buffer, capacity);
		return lengthBytesUTF8(language);
	},

	// level in LogLevel's order (Trace, Debug, Info, Warn, Error, Fatal)
	ShalltearHostWriteLog__deps: ["$UTF8ToString", "$shalltearCrashStack"],
	ShalltearHostWriteLog: (level, text, length) => {
		const line = UTF8ToString(text, length);
		console[level >= 4 ? "error" : level === 3 ? "warn" : level === 2 ? "info" : "debug"](line);
		if (Module["print"]) {
			// \u0001 + level, read back by ShalltearPage's log forwarding
			(level >= 3 ? err : out)(`\u0001${level}${line}`);
		}
	},

	$shalltearCrashStack: null,
#if !ASSERTIONS
	// a worker's crash stack, printed by Emscripten only with assertions
	$shalltearCrashStack__postset: 'if (ENVIRONMENT_IS_PTHREAD) self.addEventListener("error", ({error}) => { if (error?.stack) { ' +
		'if (!error.stack.startsWith(String(error))) err(String(error)); err(error.stack); } });',
#endif

	ShalltearHostShowEnded__proxy: "sync",
	ShalltearHostShowEnded: (code) => Module["shalltearPage"]?.ended(code),

	ShalltearHostShowLoadProgress__proxy: "async",
	ShalltearHostShowLoadProgress: (percent) => Module["shalltearPage"]?.showLoadProgress(percent),

	ShalltearHostRequest__proxy: "async",
	ShalltearHostRequest: (kind) => {
		Module["shalltearPage"]?.request(kind, "");
	},

	// sync: text read before caller frees it
	ShalltearHostRequestText__proxy: "sync",
	ShalltearHostRequestText__deps: ["$UTF8ToString"],
	ShalltearHostRequestText: (kind, text) => Module["shalltearPage"]?.request(kind, UTF8ToString(text)) ?? 0,

	ShalltearHostShowErrorDialog__proxy: "sync",
	ShalltearHostShowErrorDialog__deps: ["$UTF8ToString"],
	ShalltearHostShowErrorDialog: (title, text) => (Module["shalltearPage"]?.showErrorDialog(UTF8ToString(title), UTF8ToString(text)) ? 1 : 0),

	// answer = 0 until closed, then 1 (paths) or 2 (error) + malloc'd text
	ShalltearHostShowFileInput__proxy: "sync",
	ShalltearHostShowFileInput__sig: "ippip",
	ShalltearHostShowFileInput__deps: ["$UTF8ToString", "$stringToNewUTF8", "$FS"],
	ShalltearHostShowFileInput: (folder, extensions, multiple, answer) => {
		const close = (state, text) => {
			const words = new Int32Array(wasmMemory.buffer, answer, 2);
			words[1] = stringToNewUTF8(text);
			Atomics.store(words, 0, state);
		};
		const page = Module["shalltearPage"];
		const shown = page?.showFileInput(UTF8ToString(folder), UTF8ToString(extensions), multiple !== 0,
			(paths) => close(1, paths.join("\n")), (error) => close(2, String(error)));
		return shown ? 1 : 0;
	},

	ShalltearHostForgetFileInput__proxy: "sync",
	ShalltearHostForgetFileInput: () => Module["shalltearPage"]?.forgetFileInput(),

	ShalltearHostDownload__proxy: "sync",
	ShalltearHostDownload__sig: "vp",
	ShalltearHostDownload__deps: ["$UTF8ToString", "$FS"],
	ShalltearHostDownload: (path) => Module["shalltearPage"]?.download(UTF8ToString(path)),

	ShalltearHostSetCursor__proxy: "async",
	ShalltearHostSetCursor: (index) => Module["shalltearPage"]?.setCursor(index),

	ShalltearHostSetTitle__proxy: "sync",
	ShalltearHostSetTitle__deps: ["$UTF8ToString"],
	ShalltearHostSetTitle: (text) => {
		document.title = UTF8ToString(text);
	},

	// malloc'd copy freed by caller, or 0
	ShalltearHostPastedText__proxy: "sync",
	ShalltearHostPastedText__deps: ["$stringToNewUTF8"],
	ShalltearHostPastedText: () => {
		const text = Module["shalltearPage"]?.pastedText();
		return text == null ? 0 : stringToNewUTF8(text);
	},

	// status: 0 until answered, then a malloc'd copy or -1
	ShalltearHostReadClipboard__proxy: "async",
	ShalltearHostReadClipboard__deps: ["$stringToNewUTF8"],
	ShalltearHostReadClipboard: (status) => {
		const answer = (value) => {
			const word = new Int32Array(wasmMemory.buffer, status, 1);
			Atomics.store(word, 0, value);
			Atomics.notify(word, 0);
		};
		const read = Module["shalltearPage"]?.readClipboard();
		if (!read) {
			answer(-1);
			return;
		}
		read.then((text) => answer(stringToNewUTF8(text)), () => answer(-1));
	},

	ShalltearHostHasAPI__proxy: "sync",
	ShalltearHostHasAPI: (kind) => (Module["shalltearPage"]?.hasAPI(kind) ? 1 : 0),

	ShalltearHostKeepAwake__proxy: "async",
	ShalltearHostKeepAwake: (on) => Module["shalltearPage"]?.keepAwake(on !== 0),

	ShalltearHostVibrate__proxy: "async",
	ShalltearHostVibrate: (milliseconds) => Module["shalltearPage"]?.vibrate(milliseconds),

	$shalltearCopyText__deps: ["$stringToNewUTF8", "$lengthBytesUTF8"],
	$shalltearCopyText__postset: 'Module["shalltearCopyText"] = shalltearCopyText;',
	$shalltearCopyText: (text) => [stringToNewUTF8(text), lengthBytesUTF8(text)],

	ShalltearHostTextBegin__proxy: "sync",
	ShalltearHostTextBegin__deps: ["$UTF8ToString", "$shalltearCopyText"],
	ShalltearHostTextBegin: (kind, multiline, text, start, end, count) =>
		Module["shalltearPage"]?.beginText(kind, multiline !== 0, UTF8ToString(text), start, end, count),

	ShalltearHostTextSetState__proxy: "sync",
	ShalltearHostTextSetState__deps: ["$UTF8ToString"],
	ShalltearHostTextSetState: (text, start, end, count) => Module["shalltearPage"]?.setTextState(UTF8ToString(text), start, end, count),

	ShalltearHostTextEnd__proxy: "sync",
	ShalltearHostTextEnd: () => Module["shalltearPage"]?.endText(),

	ShalltearHostSensors__proxy: "async",
	ShalltearHostSensors: (on, slots) => Module["shalltearPage"]?.sensors(on !== 0, slots),

	ShalltearHostAwaitFrame__async: "auto",
	ShalltearHostAwaitFrame: (timeout) => new Promise((resolve) => {
		let timer = 0;
		const frame = requestAnimationFrame((time) => {
			clearTimeout(timer);
			resolve(performance.timeOrigin + time);
		});
		timer = setTimeout(() => {
			cancelAnimationFrame(frame);
			resolve(-1);
		}, timeout);
	}),

	ShalltearHostContentSize__proxy: "sync",
	ShalltearHostContentSize__deps: ["$UTF8ToString"],
	ShalltearHostContentSize: (path) => Module["shalltearContent"]?.[UTF8ToString(path)]?.size ?? -1,

	$shalltearReadContent: async (name, offset, out, size) => {
		const bytes = await Module["shalltearContent"][name].slice(offset, offset + size).arrayBuffer();
		if (bytes.byteLength !== size) {
			throw new Error(`${bytes.byteLength} of ${size} B`);
		}
		new Uint8Array(wasmMemory.buffer, out, size).set(new Uint8Array(bytes));
	},

	// damn Chrome won't free Blob slices of a blocked thread
	ShalltearHostReadContent__proxy: "async",
	// or pointers above 2 GB arrive negative
	ShalltearHostReadContent__sig: "vpdpip",
	ShalltearHostReadContent__deps: ["$UTF8ToString", "$shalltearReadContent"],
	// parts must match ContentParts in WebFile.cpp
	ShalltearHostReadContent: (path, offset, out, size, parts) => {
		const name = UTF8ToString(path);
		shalltearReadContent(name, offset, out, size).then(() => 0, (error) => {
			err(`couldn't read ${name} (${error})`);
			return 1;
		}).then((failed) => {
			const words = new Int32Array(wasmMemory.buffer, parts, 2);
			Atomics.add(words, 1, failed);
			Atomics.sub(words, 0, 1);
			Atomics.notify(words, 0);
		});
	},

	ShalltearHostTracing__proxy: "sync",
	ShalltearHostTracing: () => (new URLSearchParams(location.search).get("trace") === "1" ? 1 : 0),

	$shalltearTraceStarts: [],
	ShalltearHostTraceBegin__deps: ["$shalltearTraceStarts", "$UTF8ToString"],
	ShalltearHostTraceBegin: (name) => {
		shalltearTraceStarts.push([UTF8ToString(name), performance.now()]);
	},
	ShalltearHostTraceEnd__deps: ["$shalltearTraceStarts"],
	ShalltearHostTraceEnd: () => {
		const started = shalltearTraceStarts.pop();
		if (started) {
			performance.measure(started[0], { start: started[1], end: performance.now() });
		}
	},
});
