// TidyOS spell check
#include <algorithm>
#include <set>
#include <string.h>
#include <stdint.h>
#include "spell.h"
#include "core.h"

// the word list (dict.cpp, made by tools/packdict.py): front-coded blocks of 32 words. A word is
// [letters shared with the word before][the rest of its letters][0x80 + frequency band].
extern const uint8_t  TIDY_DICT[];
extern const size_t   TIDY_DICT_LEN;
extern const uint32_t TIDY_DICT_BLK[];
extern const size_t   TIDY_DICT_NBLK;
static const int DICT_BLOCK = 32;

static std::set<std::string> s_mine;     // "Add to dictionary"
static std::set<std::string> s_ignored;  // "Ignore" (this session)

// reads the next word at p into w (which holds the word before it); returns its band (0 = most common) and moves p on
static inline int dictNext(const uint8_t *& p, char * w, int & len)
{
  len = *p++;
  while (*p < 0x80) { if (len < 31) w[len++] = (char)*p; ++p; }
  w[len] = 0;
  return *p++ - 0x80;
}

static bool inDict(const char * w)
{
  // the last block whose first word is <= w
  size_t lo = 0, hi = TIDY_DICT_NBLK;
  char buf[32]; int len;
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    const uint8_t * p = TIDY_DICT + TIDY_DICT_BLK[mid];
    dictNext(p, buf, len);
    if (strcmp(buf, w) <= 0) lo = mid; else hi = mid;
  }
  const uint8_t * p = TIDY_DICT + TIDY_DICT_BLK[lo], * end = lo + 1 < TIDY_DICT_NBLK ? TIDY_DICT + TIDY_DICT_BLK[lo + 1] : TIDY_DICT + TIDY_DICT_LEN;
  while (p < end) {
    dictNext(p, buf, len);
    int c = strcmp(buf, w);
    if (c == 0) return true;
    if (c > 0) return false;
  }
  return false;
}

static std::string lower(const std::string & w)
{
  std::string l = w;
  for (auto & c : l) c = tolower((unsigned char)c);
  return l;
}

bool spellIsWord(const std::string & word)
{
  std::string w = word;
  while (!w.empty() && w[0] == '\'') w.erase(0, 1);
  while (!w.empty() && w.back() == '\'') w.pop_back();
  if (w.size() <= 1) return true;
  bool allCaps = true;
  for (char c : w) if (c >= 'a' && c <= 'z') allCaps = false;
  if (allCaps && w.size() <= 6) return true;                  // USB, NASA, OK...
  std::string l = lower(w);
  if (inDict(l.c_str())) return true;
  if (l.size() > 2 && l.compare(l.size() - 2, 2, "'s") == 0 && inDict(l.substr(0, l.size() - 2).c_str())) return true;   // possessive
  if (s_mine.count(l) || s_ignored.count(l)) return true;
  return false;
}

// restricted Damerau-Levenshtein distance, gives up above `limit`
static int distance(const char * a, int la, const char * b, int lb, int limit)
{
  if (abs(la - lb) > limit) return limit + 1;
  int d[3][34];
  if (la > 32 || lb > 32) return limit + 1;
  int * prev2 = d[0], * prev = d[1], * cur = d[2];
  for (int j = 0; j <= lb; ++j) prev[j] = j;
  for (int i = 1; i <= la; ++i) {
    cur[0] = i;
    int rowMin = cur[0];
    for (int j = 1; j <= lb; ++j) {
      int cost = a[i - 1] == b[j - 1] ? 0 : 1;
      int v = std::min(std::min(prev[j] + 1, cur[j - 1] + 1), prev[j - 1] + cost);
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) v = std::min(v, prev2[j - 2] + 1);
      cur[j] = v;
      rowMin = std::min(rowMin, v);
    }
    if (rowMin > limit) return limit + 1;
    int * t = prev2; prev2 = prev; prev = cur; cur = t;
  }
  return prev[lb];
}

void spellSuggest(const std::string & word, std::vector<std::string> & out, int maxCount)
{
  out.clear();
  std::string w = lower(word);
  int lw = w.size();
  if (lw < 2 || lw > 30) return;
  struct Cand { int score; char w[32]; };
  std::vector<Cand> best;
  const uint8_t * p = TIDY_DICT, * end = TIDY_DICT + TIDY_DICT_LEN;
  char cur[32]; int len = 0;
  while (p < end) {
    int band = dictNext(p, cur, len);
    if (abs(len - lw) <= 2) {
      int dist = distance(w.c_str(), lw, cur, len, 2);
      if (dist <= 2) {
        // closer first, then more common, then same first letter
        int score = dist * 100 + band * 3 + (cur[0] == w[0] ? 0 : 20);
        Cand c; c.score = score; memcpy(c.w, cur, len + 1);
        if ((int)best.size() < maxCount * 3) best.push_back(c);
        else {
          auto worst = std::max_element(best.begin(), best.end(), [](const Cand & a, const Cand & b) { return a.score < b.score; });
          if (score < worst->score) *worst = c;
        }
      }
    }
  }
  std::sort(best.begin(), best.end(), [](const Cand & a, const Cand & b) { return a.score < b.score; });
  bool cap = !word.empty() && isupper((unsigned char)word[0]);
  for (auto & c : best) {
    if ((int)out.size() >= maxCount) break;
    std::string s(c.w);
    if (cap) s[0] = toupper((unsigned char)s[0]);
    out.push_back(s);
  }
}

void spellBegin()
{
  std::string s;
  if (!readFileStr(dataPath("mywords.txt").c_str(), s)) return;
  size_t st = 0;
  for (size_t i = 0; i <= s.size(); ++i)
    if (i == s.size() || s[i] == '\n') {
      std::string w = s.substr(st, i - st);
      st = i + 1;
      if (!w.empty() && w.back() == '\r') w.pop_back();
      if (!w.empty()) s_mine.insert(lower(w));
    }
}

void spellAddWord(const std::string & word)
{
  std::string l = lower(word);
  if (l.empty() || s_mine.count(l)) return;
  s_mine.insert(l);
  std::string all;
  for (auto & w : s_mine) all += w + "\n";
  writeFileStr(dataPath("mywords.txt").c_str(), all);
}

void spellIgnore(const std::string & word) { s_ignored.insert(lower(word)); }
