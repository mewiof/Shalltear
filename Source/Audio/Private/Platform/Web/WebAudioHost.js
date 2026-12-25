addToLibrary({
	ShalltearHostWatchAudioClock__deps: ["$emscriptenGetAudioObject"],
	ShalltearHostWatchAudioClock: (context, zeroTicks) => {
		const audio = emscriptenGetAudioObject(context);
		let timer = 0;
		const publish = () => {
			clearTimeout(timer);
			const running = audio.state === "running";
			const latency = audio.outputLatency;
			const { contextTime, performanceTime } = audio.getOutputTimestamp();
			const now = performance.now();
			// timestamp without latency in Firefox, crap after a resume in Chrome
			const heard = Math.min(contextTime + (now - performanceTime) / 1e3, audio.currentTime - latency);
			const zero = running && latency > 0 ? (performance.timeOrigin + now - heard * 1e3) * 1e6 : 0;
			Atomics.store(HEAP64, zeroTicks >>> 3, BigInt(Math.round(zero)));
			timer = running ? setTimeout(publish, zero ? 250 : 25) : 0;
		};
		audio.addEventListener("statechange", publish);
		publish();
	},
	ShalltearHostAudioFrame: () => currentFrame,
	ShalltearHostAudioWanted__proxy: "sync",
	ShalltearHostAudioWanted__deps: ["$emscriptenGetAudioObject"],
	ShalltearHostAudioWanted: (context, wanted) => Module["shalltearPage"]?.setAudio(emscriptenGetAudioObject(context), wanted !== 0),
});
