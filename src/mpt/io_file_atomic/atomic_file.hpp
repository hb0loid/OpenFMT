/* SPDX-License-Identifier: BSL-1.0 OR BSD-3-Clause */

#ifndef MPT_IO_FILE_ATOMIC_ATOMIC_FILE_HPP
#define MPT_IO_FILE_ATOMIC_ATOMIC_FILE_HPP



#include "mpt/base/detect.hpp"
#include "mpt/base/integer.hpp"
#include "mpt/base/namespace.hpp"
#include "mpt/base/saturate_cast.hpp"
#include "mpt/path/os_path.hpp"
#include "mpt/path/os_path_long.hpp"
#include "mpt/system_error/system_error.hpp"

#include <stdexcept>
#include <utility>

#include <cassert>
#include <cstddef>

#if MPT_OS_WINDOWS
#include <windows.h>
#elif defined(MPT_WITH_WINAPI_TYPES)
#include <vector>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif // MPT_OS_WINDOWS



namespace mpt {
inline namespace MPT_INLINE_NS {



namespace IO {



template <typename T>
class atomic_file_lock_guard {

private:

	T & file;

public:

	atomic_file_lock_guard(T & f)
		: file(f) {
		file.lock();
	}

	~atomic_file_lock_guard() noexcept(false) {
		file.unlock();
	}

	atomic_file_lock_guard(const atomic_file_lock_guard &) = delete;
	atomic_file_lock_guard & operator=(const atomic_file_lock_guard &) = delete;
};



#if MPT_OS_WINDOWS


class atomic_file_ref {

protected:

	const mpt::PathString m_filename;
	bool m_readonly = false;
	HANDLE m_hFile = NULL;

public:

	atomic_file_ref(mpt::PathString filename)
		: m_filename(std::move(filename)) {
		DWORD attributes = GetFileAttributes(mpt::support_long_path(m_filename).c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES) {
			m_readonly = (attributes & FILE_ATTRIBUTE_READONLY) ? true : false;
		}
		m_hFile = mpt::windows::CheckFileHANDLE(CreateFile(mpt::support_long_path(m_filename).c_str(), GENERIC_READ | (m_readonly ? 0 : GENERIC_WRITE), 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));
	}

protected:

	atomic_file_ref(mpt::PathString filename, bool shared)
		: m_filename(std::move(filename)) {
		DWORD attributes = GetFileAttributes(mpt::support_long_path(m_filename).c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES) {
			m_readonly = (attributes & FILE_ATTRIBUTE_READONLY) ? true : false;
		}
		m_hFile = mpt::windows::CheckFileHANDLE(CreateFile(mpt::support_long_path(m_filename).c_str(), GENERIC_READ | (m_readonly ? 0 : GENERIC_WRITE), shared ? (FILE_SHARE_READ | (m_readonly ? 0 : FILE_SHARE_WRITE)) : 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));
	}

public:

	atomic_file_ref(const atomic_file_ref &) = delete;
	atomic_file_ref & operator=(const atomic_file_ref &) = delete;

	bool is_readonly() const {
		return m_readonly;
	}

	void lock() {
	}

	std::vector<std::byte> read() {
		std::vector<std::byte> data;
		{
			LARGE_INTEGER pos{};
			pos.QuadPart = 0;
			mpt::windows::CheckBOOL(SetFilePointerEx(m_hFile, pos, NULL, FILE_BEGIN));
		}
		LARGE_INTEGER size{};
		mpt::windows::CheckBOOL(GetFileSizeEx(m_hFile, &size));
		{
			data.resize(mpt::saturate_cast<std::size_t>(size.QuadPart));
			uint64 bytesToRead = size.QuadPart;
			uint64 bytesRead = 0;
			while (bytesToRead > 0) {
				DWORD bytesChunkToRead = mpt::saturate_cast<DWORD>(bytesToRead);
				DWORD bytesChunkRead = 0;
				mpt::windows::CheckBOOL(ReadFile(m_hFile, data.data() + bytesRead, bytesChunkToRead, &bytesChunkRead, NULL));
				bytesRead += bytesChunkRead;
				bytesToRead -= bytesChunkRead;
				if (!bytesChunkRead) {
					throw std::runtime_error("");
					break;
				}
			}
		}
		{
			LARGE_INTEGER pos{};
			pos.QuadPart = 0;
			mpt::windows::CheckBOOL(SetFilePointerEx(m_hFile, pos, NULL, FILE_BEGIN));
		}
		return data;
	}

	bool write(mpt::const_byte_span data, bool sync = false) {
		if (m_readonly) {
			return false;
		}
		{
			LARGE_INTEGER pos{};
			pos.QuadPart = 0;
			mpt::windows::CheckBOOL(SetFilePointerEx(m_hFile, pos, NULL, FILE_BEGIN));
		}
		mpt::windows::CheckBOOL(SetEndOfFile(m_hFile));
		{
			uint64 bytesToWrite = data.size();
			uint64 bytesWritten = 0;
			while (bytesToWrite > 0) {
				DWORD bytesChunkToWrite = mpt::saturate_cast<DWORD>(bytesToWrite);
				DWORD bytesChunkWritten = 0;
				mpt::windows::CheckBOOL(WriteFile(m_hFile, data.data() + bytesWritten, bytesChunkToWrite, &bytesChunkWritten, NULL));
				bytesWritten += bytesChunkWritten;
				bytesToWrite -= bytesChunkWritten;
				if (!bytesChunkWritten) {
					throw std::runtime_error("");
					break;
				}
			}
		}
		mpt::windows::CheckBOOL(SetEndOfFile(m_hFile));
		{
			LARGE_INTEGER pos{};
			pos.QuadPart = 0;
			mpt::windows::CheckBOOL(SetFilePointerEx(m_hFile, pos, NULL, FILE_BEGIN));
		}
		if (sync) {
			mpt::windows::CheckBOOL(FlushFileBuffers(m_hFile));
		}
		return true;
	}

	bool sync() {
		if (m_readonly) {
			return false;
		}
		mpt::windows::CheckBOOL(FlushFileBuffers(m_hFile));
		return true;
	}

	void unlock() {
	}

	~atomic_file_ref() {
		CloseHandle(m_hFile);
		m_hFile = NULL;
	}
};


class atomic_shared_file_ref final
	: protected atomic_file_ref {

protected:

	std::size_t m_locks = 0;

public:

	atomic_shared_file_ref(mpt::PathString filename)
		: atomic_file_ref(std::move(filename), true) {
		return;
	}

	atomic_shared_file_ref(const atomic_shared_file_ref &) = delete;
	atomic_shared_file_ref & operator=(const atomic_shared_file_ref &) = delete;

	// cppcheck-suppress duplInheritedMember
	bool is_readonly() const {
		return atomic_file_ref::is_readonly();
	}

	void lock_shared() {
		if (m_locks == 0) {
			OVERLAPPED overlapped{};
			overlapped.Internal = 0;
			overlapped.InternalHigh = 0;
			overlapped.Offset = 0x00000000;
			overlapped.OffsetHigh = 0x00000000;
			overlapped.hEvent = NULL;
			mpt::windows::CheckBOOL(LockFileEx(m_hFile, 0, 0, 0xffffffff, 0xffffffff, &overlapped));
		}
		m_locks += 1;
	}

	// cppcheck-suppress duplInheritedMember
	void lock() {
		if (m_locks == 0) {
			OVERLAPPED overlapped{};
			overlapped.Internal = 0;
			overlapped.InternalHigh = 0;
			overlapped.Offset = 0x00000000;
			overlapped.OffsetHigh = 0x00000000;
			overlapped.hEvent = NULL;
			mpt::windows::CheckBOOL(LockFileEx(m_hFile, LOCKFILE_EXCLUSIVE_LOCK, 0, 0xffffffff, 0xffffffff, &overlapped));
		}
		m_locks += 1;
	}

	// cppcheck-suppress duplInheritedMember
	std::vector<std::byte> read() {
		atomic_file_lock_guard g{*this};
		return atomic_file_ref::read();
	}

	// cppcheck-suppress duplInheritedMember
	void write(mpt::const_byte_span data, bool sync = false) {
		atomic_file_lock_guard g{*this};
		atomic_file_ref::write(data, sync);
	}

	// cppcheck-suppress duplInheritedMember
	void sync() {
		atomic_file_ref::sync();
	}

	// cppcheck-suppress duplInheritedMember
	void unlock() {
		assert(m_locks > 0);
		m_locks -= 1;
		if (m_locks == 0) {
			OVERLAPPED overlapped{};
			overlapped.Internal = 0;
			overlapped.InternalHigh = 0;
			overlapped.Offset = 0x00000000;
			overlapped.OffsetHigh = 0x00000000;
			overlapped.hEvent = NULL;
			mpt::windows::CheckBOOL(UnlockFileEx(m_hFile, 0, 0xffffffff, 0xffffffff, &overlapped));
		}
	}

	void unlock_shared() {
		assert(m_locks > 0);
		m_locks -= 1;
		if (m_locks == 0) {
			OVERLAPPED overlapped{};
			overlapped.Internal = 0;
			overlapped.InternalHigh = 0;
			overlapped.Offset = 0x00000000;
			overlapped.OffsetHigh = 0x00000000;
			overlapped.hEvent = NULL;
			mpt::windows::CheckBOOL(UnlockFileEx(m_hFile, 0, 0xffffffff, 0xffffffff, &overlapped));
		}
	}

	~atomic_shared_file_ref() {
		assert(m_locks == 0);
	}
};


#elif defined(MPT_WITH_WINAPI_TYPES)


// The same for POSIX: a file shared by several running copies, locked with flock.
class atomic_shared_file_ref final {

private:

	int m_file = -1;
	bool m_readonly = false;
	std::size_t m_locks = 0;

	static void check(bool good) {
		if (!good) {
			throw std::runtime_error(std::strerror(errno));
		}
	}

	void acquire(int kind) {
		if (m_locks == 0) {
			int result = 0;
			do {
				result = ::flock(m_file, kind);
			} while (result != 0 && errno == EINTR);
			check(result == 0);
		}
		m_locks += 1;
	}

	void release() {
		assert(m_locks > 0);
		m_locks -= 1;
		if (m_locks == 0) {
			check(::flock(m_file, LOCK_UN) == 0);
		}
	}

public:

	atomic_shared_file_ref(mpt::PathString filename) {
		const auto name = mpt::transcode<std::string>(mpt::logical_encoding::locale, filename.AsNative());
		m_file = ::open(name.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		if (m_file < 0) {
			m_readonly = true;
			m_file = ::open(name.c_str(), O_RDONLY | O_CLOEXEC);
		}
		check(m_file >= 0);
	}

	atomic_shared_file_ref(const atomic_shared_file_ref &) = delete;
	atomic_shared_file_ref & operator=(const atomic_shared_file_ref &) = delete;

	bool is_readonly() const {
		return m_readonly;
	}

	void lock_shared() {
		acquire(LOCK_SH);
	}

	void lock() {
		acquire(LOCK_EX);
	}

	void unlock() {
		release();
	}

	void unlock_shared() {
		release();
	}

	std::vector<std::byte> read() {
		atomic_file_lock_guard g{*this};
		struct stat info {};
		check(::fstat(m_file, &info) == 0);
		std::vector<std::byte> data(static_cast<std::size_t>(info.st_size));
		std::size_t done = 0;
		while (done < data.size()) {
			const ssize_t count = ::pread(m_file, data.data() + done, data.size() - done, static_cast<off_t>(done));
			if (count < 0 && errno == EINTR) {
				continue;
			}
			check(count >= 0);
			if (count == 0) {
				data.resize(done);
				break;
			}
			done += static_cast<std::size_t>(count);
		}
		return data;
	}

	void write(mpt::const_byte_span data, bool sync = false) {
		atomic_file_lock_guard g{*this};
		if (m_readonly) {
			throw std::runtime_error("read-only file");
		}
		std::size_t done = 0;
		while (done < data.size()) {
			const ssize_t count = ::pwrite(m_file, data.data() + done, data.size() - done, static_cast<off_t>(done));
			if (count < 0 && errno == EINTR) {
				continue;
			}
			check(count > 0);
			done += static_cast<std::size_t>(count);
		}
		check(::ftruncate(m_file, static_cast<off_t>(data.size())) == 0);
		if (sync) {
			this->sync();
		}
	}

	void sync() {
		check(::fsync(m_file) == 0);
	}

	~atomic_shared_file_ref() {
		assert(m_locks == 0);
		::close(m_file);
	}
};


#endif // MPT_OS_WINDOWS



} // namespace IO



} // namespace MPT_INLINE_NS
} // namespace mpt



#endif // MPT_IO_FILE_ATOMIC_ATOMIC_FILE_HPP
