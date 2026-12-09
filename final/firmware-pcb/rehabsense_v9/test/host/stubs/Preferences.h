// Preferences.h - host stub: an in-memory key/value store, empty at start.
#pragma once
#include <map>
#include <string>
class Preferences {
 public:
  bool begin(const char *, bool) { return true; }
  void end() {}
  float getFloat(const char *k, float d) { auto i = f().find(k); return i == f().end() ? d : i->second; }
  bool  getBool(const char *k, bool d)   { auto i = f().find(k); return i == f().end() ? d : i->second != 0; }
  int   getInt(const char *k, int d)     { auto i = f().find(k); return i == f().end() ? d : (int)i->second; }
  void  putFloat(const char *k, float v) { f()[k] = v; }
  void  putBool(const char *k, bool v)   { f()[k] = v ? 1 : 0; }
  void  putInt(const char *k, int v)     { f()[k] = (float)v; }
 private:
  static std::map<std::string, float> &f() { static std::map<std::string, float> m; return m; }
};
