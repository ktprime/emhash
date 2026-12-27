# API Reference

## Constructors

```cpp
HashMap();                                    // Default constructor
HashMap(size_t bucket_count);                 // Specify initial bucket count
HashMap(size_t bucket_count, float max_load_factor);  // Specify load factor (accepted for API parity on emilib1; its load factor is fixed at 5/6)
HashMap(const HashMap& other);                // Copy constructor
HashMap(HashMap&& other) noexcept;            // Move constructor
HashMap(std::initializer_list<value_type> il); // Initializer list
```

## Capacity Operations

| Method | Description |
|--------|-------------|
| `size()` / `empty()` | Element count / is empty |
| `bucket_count()` | Current bucket count |
| `load_factor()` / `max_load_factor()` | Current/max load factor |
| `reserve(n)` | Reserve space for at least n elements |
| `shrink_to_fit()` | Shrink to fit current size |

## Element Access

| Method | Description |
|--------|-------------|
| `operator[key]` | Insert or access element |
| `at(key)` | Access element; crashes the process if not found (no exceptions) |
| `find(key)` | Find element, returning `iterator` or `const_iterator`; `end()` when absent |
| `find_with_hash(key, hash)` | Find using a value previously returned by `map.hash(key)`; skips hashing but still probes and compares keys (emhash5-9) |
| `try_get(key)` | Find element, returns pointer to value (`nullptr` on failure). Pointer form is available in emhash5-9 and emilib1-4; emhash5-8 also provide the `bool try_get(key, out&)` form |
| `contains(key)` | Check if key exists |
| `count(key)` | Key occurrence count (0 or 1) |

## Modification Operations

| Method | Description |
|--------|-------------|
| `emplace(args...)` | Construct and insert from `(key, value)`, a `value_type`, or `std::piecewise_construct` tuples; returns `pair<iterator, bool>` (emhash5-9, emilib1-3) |
| `try_emplace(key, args...)` | In-place construct only if key is absent; accepts zero or multiple mapped-value ctor args, no value construction when the key exists (all map implementations; issue #104) |
| `insert({key, val})` / `insert(value_type)` | All maps accept `value_type`; emhash5-9 and emilib1-3 also accept values convertible to `value_type`. Returns `pair<iterator, bool>` |
| `insert(hint, value)` | Hint form; the hint does not change placement, and the return value is an `iterator` (emhash5-9, emilib1-3) |
| `insert(first, last)` / `insert(initializer_list)` | Insert a range or initializer list |
| `insert_unique(key, val)` | Direct insert (no existence check, best performance) |
| `try_set(key, val)` | Set value if key exists, do nothing if it doesn't. Returns `bool`. (emhash5/8, emilib1/2/3) |
| `set_get(key, val)` | Set new value, return old value (or default-constructed if key not found). Returns `ValueT`. (emhash5/8) |
| `set_get(key, val, oldv)` | Set new value, write old value to `oldv`. Returns `true` if key existed. (emilib1/2/3) |
| `erase(key)` / `erase(it)` | Delete by key (returns `size_type`) or by iterator (returns the next `iterator`) |
| `erase(first, last)` | Delete an iterator range and return the iterator following the last removed element (emhash5-9, emilib1-3) |
| `_erase(it)` | Delete element by iterator, return void (all maps and sets; faster than `erase()`) |
| `insert_or_assign(key, val)` | Insert or update value (all map implementations) |
| `erase_if(pred)` | Erase elements matching predicate (all implementations) |
| `equal_range(key)` | Get the one-element range matching key (emhash5-9; emhash9 also accepts compatible heterogeneous keys) |
| `merge(rhs)` | Move elements whose keys are absent from `*this` out of `rhs` (all map implementations) |
| `clear()` | Clear all elements |

## Heterogeneous String Lookup

When both the hash and the equality types carry an `is_transparent` typedef
(e.g. `emhash8::string_hash` + `std::equal_to<>`), the following calls
accept `std::string_view` and `const char*` directly for `std::string` keys —
no temporary `std::string` is constructed:

```cpp
emhash8::HashMap<std::string, int, emhash8::string_hash> map;
map.find(sv);        map.contains(sv);   map.count(sv);
map.at(sv);          map.erase(sv);      map.try_get(sv);
```

All forms content-hash identically to the equivalent `std::string` key.

The lookup side is uniform across all implementations: `find`/`contains`/
`count`/`at` are open templates and work heterogeneously on emhash5-9 and
emilib1-4 whenever the hasher and equality accept the compatible key (verified
for emilib4). emhash9 additionally provides heterogeneous `equal_range`.
Pointer-form `try_get(key)` is heterogeneous on emhash8/9 and
emilib1-4; the `bool try_get(key, out&)` form is exact-key on emhash5-7 and
templated on emhash8. Heterogeneous `erase(key)` is SFINAE-constrained on
emhash8/9; emhash6/7's open erase template also accepts compatible keys when
the hasher/equality support them. Only emhash8 provides the compatible-key
`bool try_get(key, out&)` form with full transparent-hash gating; emhash8's
`string_hash` further guarantees identical hashing for
`{string, string_view, char*, char[N]}`.

## Other Functions

| Method | Description |
|--------|-------------|
| `hash(key)` | Hash a key exactly as the map's normal lookup path does (emhash5-9). Use with `find_with_hash`; do not substitute the raw hasher result unless the implementation documents them as identical. emhash8 additionally provides precomputed-hash `contains/count/at/erase` and 3-arg `try_get` overloads; its `EMH_HASH_LOOKUP` marker remains defined |
| `swap(a, b)` | ADL free-function swap (`swap(a.map, b.map)`) for emhash8::HashMap; all other containers provide the member `swap()` only |

## Standard-only mode

Define `EMH_NO_NONSTD_API` before including any map header to compile
emhash5-9 and emilib1-3 against the `std::unordered_map` surface only:

- hidden: `try_get`, `set_get`, `try_set`, `insert_unique`, `insert_unique2`
  (emilib1-3), `emplace_unique` (emhash5-8), and the legacy precomputed-hash
  overloads — `find(key, hash)` (emhash5-8), `find(hash, key)` (emhash9), plus
  the hash-taking `at`/`contains`/`count` and the three-argument `try_get` on
  emhash5/8.
- kept: `hash(key)` and `find_with_hash(key, hash)` on emhash5-9, so their
  precomputed-hash lookups keep working.

On both families the standard `insert` forms (value, convertible pair, hint),
`emplace` (`(key, value)`, `value_type`, piecewise), `erase(first, last)`,
`count`/`erase(key)` returning `size_type`, and `at`/`operator[]` returning
mapped references are available. `merge`, copy construction/assignment and
the other standard operations use an internal insert path and stay available
in this mode.

## Iterators

```cpp
for (auto it = map.begin(); it != map.end(); ++it) {
    // it->first: key, it->second: value
}

// C++17 structured binding
for (const auto& [key, value] : map) { }
```
