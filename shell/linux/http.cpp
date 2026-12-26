/*
 * http.cpp
 * --------
 * Purpose: HTTP for Linux (see mptrack/HTTP.cpp) through the libcurl of the system, which also knows its certificates.
 *          The library is loaded on the first request: without it only update checks do not work.
 * Authors: OpenFMT
 */

#include "stdafx.h"

#include "../../mptrack/HTTP.h"
#include "mpt/format/join.hpp"
#include "mpt/io/io.hpp"
#include "mpt/io/io_stdstream.hpp"

#include <QtCore/QCryptographicHash>
#include <QtCore/QFile>

#include <dlfcn.h>

#include <mutex>

OPENMPT_NAMESPACE_BEGIN

namespace HTTP
{

namespace
{

// Из curl/curl.h: эти числа — часть двоичного интерфейса libcurl.so.4 и не меняются
enum Option : int
{
	optFollowLocation = 52,
	optMaxRedirects = 68,
	optLowSpeedLimit = 19,
	optLowSpeedTime = 20,
	optNoBody = 44,
	optNoProgress = 43,
	optConnectTimeout = 78,
	optNoSignal = 99,
	optProtocols = 181,
	optRedirectProtocols = 182,
	optWriteData = 10001,
	optUrl = 10002,
	optPostFields = 10015,
	optReferer = 10016,
	optUserAgent = 10018,
	optHeaders = 10023,
	optCustomRequest = 10036,
	optProgressData = 10057,
	optUserName = 10173,
	optPassword = 10174,
	optWriteFunction = 20011,
	optProgressFunction = 20219,
	optPostFieldSize = 30120,
};
constexpr int infoStatus = 0x200002, infoLength = 0x60000F;
constexpr long protocolHttp = 1, protocolHttps = 2;

struct Curl
{
	int (*globalInit)(long) = nullptr;
	void *(*init)() = nullptr;
	int (*setopt)(void *, int, ...) = nullptr;
	int (*perform)(void *) = nullptr;
	int (*getinfo)(void *, int, ...) = nullptr;
	void (*cleanup)(void *) = nullptr;
	const char *(*strerror)(int) = nullptr;
	void *(*append)(void *, const char *) = nullptr;
	void (*freeList)(void *) = nullptr;

	Curl()
	{
		void *library = nullptr;
		for(const char *name : {"libcurl.so.4", "libcurl-gnutls.so.4"})
		{
			if((library = dlopen(name, RTLD_NOW | RTLD_LOCAL)) != nullptr)
				break;
		}
		if(!library)
			return;
		const auto load = [library](auto &function, const char *name)
		{
			function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(dlsym(library, name));
			return function != nullptr;
		};
		const bool all = load(globalInit, "curl_global_init") && load(setopt, "curl_easy_setopt") && load(perform, "curl_easy_perform")
			&& load(getinfo, "curl_easy_getinfo") && load(cleanup, "curl_easy_cleanup") && load(strerror, "curl_easy_strerror")
			&& load(append, "curl_slist_append") && load(freeList, "curl_slist_free_all") && load(init, "curl_easy_init");
		if(!all || globalInit(3) != 0)
			init = nullptr;
	}
};

const Curl &Library()
{
	static const Curl curl;
	if(!curl.init)
		throw exception(U_("The library libcurl.so.4 is not installed."));
	return curl;
}

const char *Verb(Method method)
{
	switch(method)
	{
	case Method::Get: return "GET";
	case Method::Head: return "HEAD";
	case Method::Post: return "POST";
	case Method::Put: return "PUT";
	case Method::Delete: return "DELETE";
	case Method::Trace: return "TRACE";
	case Method::Options: return "OPTIONS";
	case Method::Connect: return "CONNECT";
	case Method::Patch: return "PATCH";
	}
	return "GET";
}

std::string Utf8(const mpt::ustring &text)
{
	return mpt::ToCharset(mpt::Charset::UTF8, text);
}

} // namespace


struct NativeHandle
{
	std::string userAgent;
};

Handle::Handle() : handle(std::make_unique<NativeHandle>()) { }
Handle::Handle(NativeHandle h) : handle(std::make_unique<NativeHandle>(std::move(h))) { }
Handle::operator bool() const { return !handle->userAgent.empty(); }
bool Handle::operator!() const { return handle->userAgent.empty(); }
Handle &Handle::operator=(NativeHandle h)
{
	*handle = std::move(h);
	return *this;
}
Handle::operator NativeHandle() { return *handle; }
Handle::~Handle() { }


InternetSession::InternetSession(mpt::ustring userAgent)
{
	Library();
	internet = NativeHandle{Utf8(userAgent)};
}

InternetSession::operator NativeHandle()
{
	return internet;
}


Result Request::operator()(InternetSession &internet) const
{
	const Curl &curl = Library();
	progress(Progress::Start, 0, std::nullopt);

	struct State
	{
		const Curl &curl;
		void *easy;
		std::ostream *output;
		std::function<void(Progress, uint64, std::optional<uint64>)> report;
		Result result;
		uint64 transferred = 0;
		bool begun = false;
		std::exception_ptr error;  // исключения не должны проходить через код libcurl

		void Begin()
		{
			if(std::exchange(begun, true))
				return;
			long status = 0;
			int64_t length = -1;
			curl.getinfo(easy, infoStatus, &status);
			curl.getinfo(easy, infoLength, &length);
			result.Status = static_cast<uint64>(status);
			if(length >= 0)
				result.ContentLength = static_cast<uint64>(length);
			report(Progress::ResponseReceived, 0, std::nullopt);
			report(Progress::TransferBegin, 0, result.ContentLength);
		}

		static size_t Write(const char *data, size_t size, size_t count, void *user)
		{
			State &self = *static_cast<State *>(user);
			try
			{
				self.Begin();
				const auto bytes = mpt::byte_cast<mpt::const_byte_span>(mpt::as_span(data, size * count));
				if(!self.output)
					self.result.Data.insert(self.result.Data.end(), bytes.begin(), bytes.end());
				else if(!mpt::IO::WriteRaw(*self.output, bytes))
					throw exception(U_("Writing output file failed."));
				self.transferred += bytes.size();
				self.report(Progress::TransferRunning, self.transferred, self.result.ContentLength);
				return bytes.size();
			} catch(...)
			{
				self.error = std::current_exception();
				return 0;
			}
		}

		// Вызывается и тогда, когда данных нет: иначе окно не отвечало бы, пока сеть молчит
		static int Tick(void *user, int64_t, int64_t, int64_t, int64_t)
		{
			State &self = *static_cast<State *>(user);
			if(self.error)
				return 1;
			try
			{
				self.report(self.begun ? Progress::TransferRunning : Progress::RequestOpened, self.transferred, self.result.ContentLength);
				return 0;
			} catch(...)
			{
				self.error = std::current_exception();
				return 1;
			}
		}
	};

	const std::unique_ptr<void, void (*)(void *)> easy(curl.init(), curl.cleanup);
	if(!easy)
		throw exception(U_("libcurl could not be started."));
	State state{curl, easy.get(), outputStream, [this](Progress kind, uint64 done, std::optional<uint64> size) { progress(kind, done, size); }, {}, 0, false, nullptr};

	std::string url = (protocol == Protocol::HTTP ? "http://" : "https://") + Utf8(host);
	if(port != Port::Default)
		url += ":" + std::to_string(static_cast<unsigned int>(port));
	url += Utf8(path);
	bool first = true;
	for(const auto &[key, value] : query)
	{
		if(key.empty() && value.empty())
			continue;
		url += (std::exchange(first, false) ? "?" : "&") + Utf8(key);
		if(!value.empty())
			url += "=" + Utf8(value);
	}

	std::vector<std::string> lines;
	if(!acceptMimeTypes.empty())
		lines.push_back("Accept: " + mpt::join_format(acceptMimeTypes, std::string(", ")));
	if(!dataMimeType.empty())
		lines.push_back("Content-Type: " + dataMimeType);
	if(flags & NoCache)
		lines.push_back("Cache-Control: no-cache");
	for(const auto &[key, value] : headers)
		lines.push_back(key + ": " + value);
	std::unique_ptr<void, void (*)(void *)> list(nullptr, curl.freeList);
	for(const auto &line : lines)
	{
		if(void *longer = curl.append(list.get(), line.c_str()))
		{
			list.release();
			list.reset(longer);
		}
	}

	const std::string agent = NativeHandle(internet).userAgent, user = Utf8(username), secret = Utf8(password), from = Utf8(referrer);
	const auto set = [&](Option option, auto value) { curl.setopt(easy.get(), option, value); };
	set(optUrl, url.c_str());
	set(optUserAgent, agent.c_str());
	set(optNoSignal, 1L);
	set(optConnectTimeout, 30L);
	set(optLowSpeedLimit, 1L);
	set(optLowSpeedTime, 60L);
	set(optProtocols, protocol == Protocol::HTTP ? protocolHttp | protocolHttps : protocolHttps);
	set(optRedirectProtocols, protocol == Protocol::HTTP ? protocolHttp | protocolHttps : protocolHttps);
	set(optFollowLocation, (flags & AutoRedirect) ? 1L : 0L);
	set(optMaxRedirects, 10L);
	if(!user.empty())
		set(optUserName, user.c_str());
	if(!secret.empty())
		set(optPassword, secret.c_str());
	if(!from.empty())
		set(optReferer, from.c_str());
	if(!data.empty())
	{
		set(optPostFieldSize, static_cast<int64_t>(data.size()));
		set(optPostFields, reinterpret_cast<const char *>(data.data()));
	}
	if(method == Method::Head)
		set(optNoBody, 1L);
	else if(method != Method::Get || !data.empty())
		set(optCustomRequest, Verb(method));
	if(list)
		set(optHeaders, list.get());
	set(optWriteFunction, &State::Write);
	set(optWriteData, static_cast<void *>(&state));
	set(optProgressFunction, &State::Tick);
	set(optProgressData, static_cast<void *>(&state));
	set(optNoProgress, 0L);

	const int code = curl.perform(easy.get());
	if(state.error)
		std::rethrow_exception(state.error);
	if(code != 0)
		throw exception(mpt::ToUnicode(mpt::Charset::UTF8, curl.strerror(code)));
	state.Begin();
	progress(Progress::TransferDone, state.transferred, state.result.ContentLength);
	return std::move(state.result);
}


std::vector<std::byte> FileSHA256(const mpt::PathString &path)
{
	QFile file(QString::fromStdString(path.ToUTF8()));
	QCryptographicHash hash(QCryptographicHash::Sha256);
	if(!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
		return {};
	const QByteArray result = hash.result();
	const auto bytes = mpt::byte_cast<mpt::const_byte_span>(mpt::as_span(result.constData(), static_cast<std::size_t>(result.size())));
	return {bytes.begin(), bytes.end()};
}

} // namespace HTTP

OPENMPT_NAMESPACE_END
