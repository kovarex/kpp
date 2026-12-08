// kpp login (docs/build.md, "Publishing a library"; kppnet/registry/layout.md, "Publishing"): the SSH key kpp publish
// signs with, added to its publisher's account on a registry over HTTPS (kpp.net's registry.cgi), which proves the
// address with a code it mails there, and makes the account when the address has none.
#include "Project/Internal.hpp"
#ifndef _WIN32
#include <unistd.h>
#endif

namespace projects
{
  namespace
  {
    int fail(const std::string& message)
    {
      fprintf(stderr, "error: kpp login: %s\n", message.c_str());
      return 1;
    }

    // The computer's name, which the account page shows beside its key: COMPUTERNAME on Windows, the host's name elsewhere.
    std::string computerName()
    {
#ifdef _WIN32
      const char* name = getenv("COMPUTERNAME");
      return name ? name : "";
#else
      char name[256] = {};
      if (gethostname(name, sizeof(name) - 1) != 0)
        return "";
      return name;
#endif
    }

    // An answer: asked for on a terminal, else the next line of stdin; "" at its end.
    std::string answer(bool asking, const std::string& question) { return ask(asking ? question.c_str() : ""); }

    // What the registry said, its line ends and its "error: " left out.
    std::string said(std::string text)
    {
      while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
      return text.rfind("error: ", 0) == 0 ? text.substr(7) : text;
    }

    // The public half of key (key.pub) into line, its type and base64 alone; false with error set when it is not there
    // or is no Ed25519 key. A key that is not there is made first when someone answers.
    bool publicKey(const fs::path& key, bool asking, std::string& line, std::string& error)
    {
      std::error_code ec;
      fs::path keygen = sshKeygen();
      if (!fs::exists(key, ec))
      {
        if (keygen.empty())
          error = key.string() + " is not there, and OpenSSH's ssh-keygen, which makes one, is not on PATH";
        else if (!asking)
          error = key.string() + " is not there: make it with ssh-keygen -t ed25519 -f " + key.string() + ", or name another with --key FILE";
        else if (std::string yes = ask(("kpp: " + key.string() + " is not there: make it now with ssh-keygen -t ed25519? [Y/n] ").c_str());
                 !yes.empty() && yes != "y" && yes != "Y")
          error = "no key to add: --key FILE names one";
        if (!error.empty())
          return false;
        // ~/.ssh made for the key is its owner's alone, as OpenSSH wants it.
        if (fs::create_directories(key.parent_path(), ec))
          fs::permissions(key.parent_path(), fs::perms::owner_all, fs::perm_options::replace, ec);
        host::Run how; // (ssh-keygen asks for a passphrase on the terminal itself)
        std::string why;
        int code = host::run(keygen.string(), {"-t", "ed25519", "-f", key.string()}, how, why);
        if (code != 0 || !fs::exists(key, ec))
        {
          error = "ssh-keygen -t ed25519 -f " + key.string() + " made no key (exit " + std::to_string(code) + ")" + (why.empty() ? "" : ": " + why);
          return false;
        }
      }
      fs::path pub = key;
      pub += ".pub";
      std::string text;
      if (!readBytes(pub, text))
      {
        error = pub.string() + " is not there, the public half of " + key.string() + ": ssh-keygen -y -f " + key.string() + " > " + pub.string() +
                " writes it";
        return false;
      }
      text = text.substr(0, text.find_first_of("\r\n"));
      size_t type = text.find(' '), base64 = type == std::string::npos ? type : text.find(' ', type + 1);
      std::string kind = text.substr(0, type);
      if (type == std::string::npos || (kind != "ssh-ed25519" && kind != "sk-ssh-ed25519@openssh.com"))
      {
        error = pub.string() + " is no Ed25519 key, and kpp.net takes Ed25519 keys (ssh-keygen -t ed25519, or ed25519-sk for a hardware key)";
        return false;
      }
      line = text.substr(0, base64);
      return true;
    }
  }

  // kpp login --registry URL [--key FILE] [--email ADDRESS] [--name NAME]: the key kpp publish signs with (--key, else
  // KPP_PUBLISH_KEY, else ~/.ssh/id_ed25519; made with ssh-keygen when it is not there and someone answers) added to the
  // account of the address on the registry at URL, after the code the registry mails there; the account made, named
  // NAME (asked for), when the address has none. Its two requests go beside the publish URL that the registry's
  // index/config.json names (.../publish): .../login/code with the address, then .../login/key with the address, the
  // code, the public key, the computer's name and a new account's name. What it asks for is read from stdin when no one
  // answers on a terminal, a line each: the address, the code, a new account's name.
  int loginRegistry(const fs::path& from, int argc, char** argv)
  {
    std::string registry, keyArgument, email, name;
    for (int i = 2; i < argc; ++i)
    {
      std::string arg = argv[i];
      if (arg == "--registry" && i + 1 < argc)
      {
        if (!registryArgument(from, argv[++i], registry))
          return 2;
      }
      else if (arg == "--key" && i + 1 < argc)
        keyArgument = (from / argv[++i]).lexically_normal().string();
      else if ((arg == "--email" || arg == "--name") && i + 1 < argc)
        (arg == "--email" ? email : name) = argv[++i];
      else
      {
        fprintf(stderr, "error: kpp login --registry URL [--key FILE] [--email ADDRESS] [--name NAME]: %s is not one of its arguments%s\n", arg.c_str(),
                arg == "--registry" || arg == "--key" || arg == "--email" || arg == "--name" ? " (it needs a value)" : "");
        return 2;
      }
    }
    if (!httpsUrl(registry))
      return fail("it adds this computer's key to your account on a registry over HTTPS: --registry https://... (kpp.net's: "
                  "https://kpp.net/registry/)");
    bool asking = interactiveInput();
    std::error_code ec;
    fs::path work = fs::temp_directory_path(ec) / ("kpp-login-" + std::to_string(host::processId()));
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    struct Gone
    {
      fs::path path;
      ~Gone()
      {
        std::error_code ignored;
        fs::remove_all(this->path, ignored);
      }
    } gone{work};

    std::string publishUrl, error;
    if (!registryPublishUrl(registry, work, publishUrl, error))
      return fail(error);
    const std::string publish = "/publish";
    if (publishUrl.size() <= publish.size() || publishUrl.compare(publishUrl.size() - publish.size(), publish.size(), publish) != 0)
      return fail(registry + " takes no logins: its publish URL " + publishUrl + " does not end in /publish, beside which kpp login's requests go");
    std::string base = publishUrl.substr(0, publishUrl.size() - publish.size());
    fs::path key = signingKey(keyArgument);
    if (key.empty())
      return fail("there is no key to add: --key FILE, or KPP_PUBLISH_KEY, or a home directory with .ssh/id_ed25519");
    std::string line;
    if (!publicKey(key, asking, line, error))
      return fail(error);
    if (email.empty())
      email = answer(asking, "kpp: your email address on " + registry + ": ");
    if (email.empty())
      return fail("it needs your email address: --email ADDRESS, or type it when kpp asks");

    // The code, mailed to the address.
    int status = 0;
    std::string text;
    if (!postFields(base + "/login/code", work, {{"email", email}}, status, text, error))
      return fail(error);
    if (status != 200)
      return fail(base + "/login/code refused " + email + " (HTTP " + std::to_string(status) + "): " + said(text));
    printf("kpp: %s\n", said(text).c_str());
    fflush(stdout);
    std::string code = answer(asking, "kpp: the code from the mail: ");

    // The key, with the code: a wrong code is asked for again on a terminal, and an address no account has asks for the
    // new account's name.
    std::string computer = computerName();
    for (;;)
    {
      if (code.empty())
        return fail("it needs the code the registry mailed to " + email + ": kpp login again sends a new one");
      std::vector<std::pair<std::string, std::string>> fields = {{"email", email}, {"code", code}, {"key", line}, {"computer", computer}};
      if (!name.empty())
        fields.push_back({"name", name});
      if (!postFields(base + "/login/key", work, fields, status, text, error))
        return fail(error);
      if (status == 200)
      {
        printf("kpp: %s: %s\n", registry.c_str(), said(text).c_str());
        return 0;
      }
      if (status == 404 && name.empty())
      {
        printf("kpp: %s\n", said(text).c_str());
        name = answer(asking, "kpp: the name the registry shows for you, your new account's (lowercase letters, digits, - and _): ");
        if (name.empty())
          return fail("a new account needs a name: --name NAME, or type it when kpp asks");
        continue;
      }
      if (status == 403 && asking)
      {
        printf("kpp: %s\n", said(text).c_str());
        code = ask("kpp: the code from the mail: ");
        continue;
      }
      return fail(base + "/login/key refused " + key.string() + ".pub (HTTP " + std::to_string(status) + "): " + said(text));
    }
  }
}
