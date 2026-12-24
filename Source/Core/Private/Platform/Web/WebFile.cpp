#include "Platform/NativeFile.h"
#include "Platform/Posix/PosixFile.h"

#include "Shalltear/Core/Memory.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>

#include <emscripten/threading.h>
#include <sys/stat.h>

extern "C" {
double ShalltearHostContentSize(const char* path);
void ShalltearHostReadContent(const char* path, double offset, Shalltear::u8* out, int size, void* parts);
}

namespace Shalltear::Platform {

	namespace {

		constexpr size_t CONTENT_READ_PART = 4u << 20;
		constexpr i32 CONTENT_PARTS_IN_FLIGHT = 4;

		// file system descriptor, or a content path
		struct WebFile {
			int descriptor = -1;
			str content;
			u64 size = 0;
		};

		// must match ShalltearHostReadContent in ShalltearHost.js
		struct ContentParts {
			std::atomic<i32> pending{0};
			std::atomic<i32> failed{0};
		};
		static_assert(offsetof(ContentParts, failed) == 4 && sizeof(ContentParts) == 8);

		WebFile* OfDescriptor(int descriptor) {
			if (descriptor < 0) {
				return nullptr;
			}
			WebFile* file = New<WebFile>(MemTag::Platform);
			file->descriptor = descriptor;
			return file;
		}

		void WaitForParts(ContentParts& parts, i32 allowed) {
			for (i32 pending = parts.pending.load(); pending > allowed; pending = parts.pending.load()) {
				emscripten_futex_wait(&parts.pending, static_cast<u32>(pending), INFINITY);
			}
		}

		bool ReadContentAt(const WebFile& file, u64 offset, std::span<u8> out) {
			if (offset > file.size || out.size() > file.size - offset) {
				return false;
			}
			ContentParts parts;
			for (size_t done = 0; done < out.size();) {
				const size_t part = std::min(out.size() - done, CONTENT_READ_PART);
				WaitForParts(parts, CONTENT_PARTS_IN_FLIGHT - 1);
				parts.pending.fetch_add(1);
				ShalltearHostReadContent(file.content.c_str(), static_cast<double>(offset + done), out.data() + done, static_cast<int>(part),
										 &parts);
				done += part;
			}
			WaitForParts(parts, 0);
			return parts.failed.load() == 0;
		}

	} // anonymous namespace

	void* OpenFileForRead(const str& utf8Path, FileSharing) {
		return OfDescriptor(Posix::OpenDescriptorForRead(utf8Path.c_str()));
	}

	void* OpenContentFile(std::string_view relativePath, u64& outBase, u64& outSize) {
		str path(relativePath);
		const double size = ShalltearHostContentSize(path.c_str());
		if (size < 0.0) {
			return nullptr;
		}
		WebFile* file = New<WebFile>(MemTag::Platform);
		file->content = std::move(path);
		file->size = static_cast<u64>(size);
		outBase = 0;
		outSize = file->size;
		return file;
	}

	void* ReopenFile(void* file, FileSharing) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return nullptr;
		}
		if (!web->content.empty()) {
			return New<WebFile>(MemTag::Platform, *web);
		}
		return OfDescriptor(Posix::DuplicateDescriptor(web->descriptor));
	}

	void CloseFile(void* file) {
		if (WebFile* web = static_cast<WebFile*>(file)) {
			if (web->descriptor >= 0) {
				Posix::CloseDescriptor(web->descriptor);
			}
			Delete(web);
		}
	}

	bool CanReplaceFile(const str&) {
		return true;
	}

	bool GetFileSize(void* file, u64& outSize) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return false;
		}
		if (!web->content.empty()) {
			outSize = web->size;
			return true;
		}
		return Posix::GetDescriptorSize(web->descriptor, outSize);
	}

	bool ReadFileAt(void* file, u64 offset, std::span<u8> out) {
		const WebFile* web = static_cast<const WebFile*>(file);
		if (!web) {
			return false;
		}
		return web->content.empty() ? Posix::ReadDescriptorAt(web->descriptor, offset, out) : ReadContentAt(*web, offset, out);
	}

	u64 GetFileCreationTimeUnix(const str& utf8Path) {
		struct stat status{};
		if (::stat(utf8Path.c_str(), &status) != 0 || status.st_mtime <= 0) {
			return 0;
		}
		return static_cast<u64>(status.st_mtime);
	}

	DirectoryWatcher* StartDirectoryWatcher(const Path&, FileWatcher::Callback) {
		return nullptr;
	}

	void StopDirectoryWatcher(DirectoryWatcher*) {
	}

} // namespace Shalltear::Platform
