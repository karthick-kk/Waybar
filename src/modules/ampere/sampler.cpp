#include "modules/ampere/sampler.hpp"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace waybar::modules::ampere {

namespace {

std::string readFile(const std::string& path) {
  std::ifstream f(path);
  if (!f) return "";
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

bool readIntFile(const std::string& path, long& out) {
  std::string s = readFile(path);
  if (s.empty()) return false;
  const auto end = s.find_first_not_of("0123456789-");
  if (end == 0) return false;  // no leading numeric run (e.g. "N/A") -> would throw
  out = std::stol(s.substr(0, end == std::string::npos ? s.size() : end));
  return true;
}

// "MemTotal:" / "MemAvailable:" key -> kB value, -1 if absent
long meminfoField(const std::string& content, const std::string& key) {
  auto pos = content.find(key);
  if (pos == std::string::npos) return -1;
  pos += key.size();
  while (pos < content.size() && (content[pos] == ' ' || content[pos] == '\t')) pos++;
  if (pos >= content.size()) return -1;
  long v = 0;
  if (std::sscanf(content.c_str() + pos, "%ld", &v) != 1) return -1;
  return v;
}

}  // namespace

CpuTimes parseCpuStat(const std::string& firstLine) {
  CpuTimes t;
  std::istringstream ss(firstLine);
  std::string tag;
  double v[10] = {0};
  ss >> tag;
  for (int i = 0; i < 10 && ss; ++i) ss >> v[i];
  // v: user nice system idle iowait irq softirq steal guest guest_nice
  t.busy = v[0] + v[1] + v[2] + v[5] + v[6] + v[7];
  t.all = t.busy + v[3] + v[4];
  return t;
}

double cpuPctFromDelta(double busy, double all, double prevBusy, double prevAll) {
  const double dBusy = busy - prevBusy;
  const double dAll = all - prevAll;
  if (dAll <= 0) return 0.0;
  double pct = dBusy / dAll * 100.0;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

double memPctFromInfo(const std::string& content) {
  const long total = meminfoField(content, "MemTotal:");
  const long avail = meminfoField(content, "MemAvailable:");
  if (total <= 0 || avail < 0) return -1.0;
  double pct = (total - avail) / static_cast<double>(total) * 100.0;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

Sampler::Sampler() { resolveSensor(); }

double Sampler::cpuPct() {
  const std::string line = readFile("/proc/stat");
  auto eol = line.find('\n');
  const std::string first = eol == std::string::npos ? line : line.substr(0, eol);
  const CpuTimes now = parseCpuStat(first);
  double pct = 0.0;
  if (cpuPrimed_) {
    pct = cpuPctFromDelta(now.busy, now.all, prevBusy_, prevAll_);
  }
  prevBusy_ = now.busy;
  prevAll_ = now.all;
  cpuPrimed_ = true;
  return pct;
}

double Sampler::memPct() {
  const double pct = memPctFromInfo(readFile("/proc/meminfo"));
  return pct < 0 ? 0.0 : pct;
}

void Sampler::resolveSensor() {
  // hwmon pass
  std::string pkg, tc, first;
  auto setCandidate = [&](const std::string& slot, const std::string& which) {
    // slot = "hwmonN/tempM"; which = "pkg" | "tc" | "first"
    if (which == "pkg" && pkg.empty()) pkg = slot;
    else if (which == "tc" && tc.empty()) tc = slot;
    else if (which == "first" && first.empty()) first = slot;
  };
  for (int hw = 0; hw < 32; hw++) {
    char base[64];
    std::snprintf(base, sizeof(base), "/sys/class/hwmon/hwmon%d", hw);
    std::string name = readFile(std::string(base) + "/name");
    // trim trailing newline
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r')) name.pop_back();
    for (int n = 1; n <= 16; n++) {
      char slot[96];
      std::snprintf(slot, sizeof(slot), "%s/temp%d", base, n);
      long val;
      if (!readIntFile(std::string(slot) + "_input", val)) continue;
      std::string label = readFile(std::string(slot) + "_label");
      while (!label.empty() && (label.back() == '\n' || label.back() == '\r')) label.pop_back();
      // case-insensitive "package" check (labels are "Package id 0")
      std::string lower;
      for (char c : label) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (name == "coretemp" && lower.find("package") != std::string::npos) {
        setCandidate(slot, "pkg");
      } else if (name == "TCPU") {
        setCandidate(slot, "tc");
      } else {
        setCandidate(slot, "first");
      }
    }
  }
  std::string chosen = !pkg.empty() ? pkg : (!tc.empty() ? tc : first);
  if (!chosen.empty()) {
    tempInputPath_ = chosen + "_input";
    if (readFile(chosen + "_max").size() > 1) tempMaxPath_ = chosen + "_max";
    return;
  }
  // thermal zone fallback: prefer a zone of type "TCPU" (case-insensitive),
  // else the first readable thermal_zoneN
  std::string firstZone;
  for (int z = 0; z < 64; z++) {
    char slot[64];
    std::snprintf(slot, sizeof(slot), "/sys/class/thermal/thermal_zone%d", z);
    long val;
    if (!readIntFile(std::string(slot) + "/temp", val)) continue;
    if (firstZone.empty()) firstZone = slot;
    std::string type = readFile(std::string(slot) + "/type");
    while (!type.empty() && (type.back() == '\n' || type.back() == '\r')) type.pop_back();
    std::string upper;
    for (char c : type) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (upper == "TCPU") {
      tempInputPath_ = std::string(slot) + "/temp";
      return;
    }
  }
  if (!firstZone.empty()) tempInputPath_ = firstZone + "/temp";
}

TempReading Sampler::temp() const {
  TempReading r;
  if (tempInputPath_.empty()) return r;
  long milli;
  if (!readIntFile(tempInputPath_, milli)) return r;
  r.ok = true;
  r.celsius = milli / 1000.0;
  if (!tempMaxPath_.empty()) {
    long maxMilli;
    if (readIntFile(tempMaxPath_, maxMilli) && maxMilli > 0) r.maxC = maxMilli / 1000.0;
  }
  return r;
}

}  // namespace waybar::modules::ampere
