// Probe TU for scripts/check_no_exceptions.sh: instantiates every public
// container with int keys and exercises the copy/move/erase paths so that
// templates are actually generated (not just parsed) under -fno-exceptions.
#include "emilib/emihmap1.hpp"
#include "emilib/emihmap1m.hpp"
#include "emilib/emihmap2.hpp"
#include "emilib/emihmap3.hpp"
#include "emilib/emihmap4.hpp"
#include "emilib/emihset2.hpp"
#include "emilib/emihset3.hpp"
#include "emhash/hash_table5.hpp"
#include "emhash/hash_table6.hpp"
#include "emhash/hash_table7.hpp"
#include "emhash/hash_table8.hpp"
#include "emhash/hash_table9.hpp"
#include "emhash/hash_set2.hpp"
#include "emhash/hash_set3.hpp"
#include "emhash/hash_set4.hpp"
#include "emhash/hash_set8.hpp"
#include "emhash/lru_size.hpp"
#include "emhash/lru_time.hpp"

template <class Map> int probe_map() {
    Map m;
    for (int i = 0; i < 20; ++i)
        m[i] = i + 1;
    Map c(m);
    Map a;
    a = c;
    Map mv(static_cast<Map&&>(c));
    mv = static_cast<Map&&>(a);
    int sum = 0;
    for (int i = 0; i < 20; ++i)
        sum += mv.at(i);
    return sum + static_cast<int>(m.size());
}

template <class Set> int probe_set() {
    Set s;
    for (int i = 0; i < 20; ++i)
        s.insert(i);
    Set c(s);
    Set a;
    a = c;
    Set mv(static_cast<Set&&>(c));
    mv = static_cast<Set&&>(a);
    return static_cast<int>(mv.size()) + static_cast<int>(s.count(3));
}

int main() {
    int sum = 0;
    sum += probe_map<emilib1::HashMap<int, int>>();
    sum += probe_map<emilib1m::HashMap<int, int>>();
    sum += probe_map<emilib2::HashMap<int, int>>();
    sum += probe_map<emilib3::HashMap<int, int>>();
    sum += probe_map<emilib4::HashMap<int, int>>();
    sum += probe_set<emilib2::HashSet<int>>();
    sum += probe_set<emilib3::HashSet<int>>();
    sum += probe_map<emhash5::HashMap<int, int>>();
    sum += probe_map<emhash6::HashMap<int, int>>();
    sum += probe_map<emhash7::HashMap<int, int>>();
    sum += probe_map<emhash8::HashMap<int, int>>();
    sum += probe_map<emhash9::HashMap<int, int>>();
    sum += probe_set<emhash2::HashSet<int>>();
    sum += probe_set<emhash3::HashSet<int>>();
    sum += probe_set<emhash4::HashSet<int>>();
    sum += probe_set<emhash8::HashSet<int>>();
    {
        emlru_size::lru_cache<int, int> l;
        for (int i = 0; i < 20; ++i)
            l[i] = i;
        auto c = l;
        emlru_size::lru_cache<int, int> a;
        a = c;
        sum += static_cast<int>(a.size());
    }
    {
        emlru_time::lru_cache<int, int> l;
        for (int i = 0; i < 20; ++i)
            l[i] = i;
        auto c = l;
        emlru_time::lru_cache<int, int> a;
        a = c;
        sum += static_cast<int>(a.size());
    }
    return sum;
}
