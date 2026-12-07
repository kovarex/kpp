// A registry over HTTPS (docs/build.md, "A registry over HTTPS"): a store's files downloaded, and a release sent to
// the registry's publish URL, through curl, which Windows 10 and later, macOS and Linux distributions carry (as kpp
// publish runs OpenSSH's ssh-keygen). curl takes the system's certificates, or those CURL_CA_BUNDLE names, and
// HTTPS_PROXY; kpp follows no redirect and takes https:// only.
#include "Project/Internal.hpp"

namespace projects
{
  namespace
  {
    // curl: on PATH, else Windows' own (System32\curl.exe).
    fs::path curlProgram()
    {
      fs::path found = host::findOnPath("curl");
#ifdef _WIN32
      std::error_code ec;
      if (const char* windows = getenv("SystemRoot"); found.empty() && windows && fs::is_regular_file(fs::path(windows) / "System32" / "curl.exe", ec))
        found = fs::path(windows) / "System32" / "curl.exe";
#endif
      return found;
    }

    // curl run with arguments, in directory: its response written to body (a file), its status into status (0 when
    // no response came), its own complaint into error. False when curl did not run or got no response.
    bool curl(const std::vector<std::string>& arguments, const fs::path& directory, const fs::path& body, int& status, std::string& error)
    {
      status = 0;
      fs::path program = curlProgram();
      if (program.empty())
      {
        error = "kpp reaches a registry over HTTPS with curl, which is not on PATH (on FreeBSD: pkg install curl)";
        return false;
      }
      fs::path written = body, complaint = body;
      written += ".status";
      complaint += ".error";
      std::error_code ec;
      fs::remove(written, ec);
      fs::remove(complaint, ec);
      std::vector<std::string> all = {"--silent", "--show-error", "--proto", "=https", "--connect-timeout", "30", "--max-time", "900",
                                      "--output", body.string(), "--write-out", "%{http_code}", "--stderr", complaint.string()};
      // Certificates CURL_CA_BUNDLE names, given to curl itself: Windows' curl (Schannel) ignores the variable. A CA
      // named so is a private one, which often names no revocation list, so Schannel checks revocation only where the
      // certificates name a list that can be reached.
      if (const char* bundle = getenv("CURL_CA_BUNDLE"); bundle && *bundle)
      {
        all.push_back("--cacert");
        all.push_back(bundle);
#ifdef _WIN32
        all.push_back("--ssl-revoke-best-effort");
#endif
      }
      all.insert(all.end(), arguments.begin(), arguments.end());
      host::Run how;
      how.directory = directory;
      how.appendTo = written;
      std::string why;
      int code = host::run(program.string(), all, how, why);
      std::string text, said;
      readBytes(written, text);
      readBytes(complaint, said);
      fs::remove(written, ec);
      fs::remove(complaint, ec);
      while (!said.empty() && (said.back() == '\n' || said.back() == '\r'))
        said.pop_back();
      if (said.rfind("curl: (", 0) == 0 && said.find(") ") != std::string::npos)
        said = said.substr(said.find(") ") + 2); // (curl: (60) SSL certificate problem: ... says its exit code again)
      status = atoi(text.c_str());
      if (code == 0 && status > 0)
        return true;
      error = code < 0 ? "curl did not start: " + why : "curl " + std::to_string(code) + (said.empty() ? "" : ": " + said);
      return false;
    }
  }

  bool httpsUrl(const std::string& text)
  {
    return text.size() > 8 && text.rfind("https://", 0) == 0 && text.find_first_of(" \t\r\n\"<>\\^`{|}") == std::string::npos;
  }

  bool download(const std::string& url, const fs::path& file, int& status, std::string& error)
  {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path partial = file;
    partial += ".partial-" + std::to_string(host::processId());
    bool got = curl({url}, fs::path(), partial, status, error);
    if (got && status == 200)
    {
      fs::rename(partial, file, ec);
      if (!ec)
        return true;
      error = "cannot move " + partial.string() + " to " + file.string() + ": " + ec.message();
    }
    else if (got)
      error = "HTTP " + std::to_string(status);
    std::error_code ignored;
    fs::remove(partial, ignored);
    error = url + ": " + error;
    return false;
  }

  bool registryArgument(const fs::path& from, const std::string& value, std::string& registry)
  {
    if (value.rfind("http://", 0) == 0 || (value.rfind("https://", 0) == 0 && !httpsUrl(value)))
    {
      fprintf(stderr, "error: --registry %s: a registry is a store's directory or an https:// URL\n", value.c_str());
      return false;
    }
    if (httpsUrl(value))
      registry = value.back() == '/' ? value : value + "/";
    else
      registry = (from / value).lexically_normal().string();
    return true;
  }

  bool postForm(const std::string& url, const fs::path& directory, const std::vector<std::pair<std::string, std::string>>& parts, int& status,
                std::string& body, std::string& error)
  {
    std::vector<std::string> arguments;
    for (const auto& [name, file] : parts)
    {
      arguments.push_back("--form");
      arguments.push_back(name + "=@" + file);
    }
    arguments.push_back(url);
    fs::path response = directory / "response.txt";
    std::error_code ec;
    fs::remove(response, ec);
    bool got = curl(arguments, directory, response, status, error);
    body.clear();
    readBytes(response, body);
    fs::remove(response, ec);
    if (!got)
      error = url + ": " + error;
    return got;
  }
}
