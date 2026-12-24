/*
 * The atomic builtins (src/builtins.h): exchange, fetch-add, load and store
 * of int, unsigned, enum and pointer objects. The objects are globals, locals,
 * members reached through a pointer and members of a named struct, array
 * elements, and words reached through a cast pointer or a pointer a function
 * returns. Results are used, thrown away, returned, and assigned to the
 * variable that was the value written. Members beyond the reach of the
 * instruction's 12-bit offset are covered too, and values of the char and
 * short types, which are converted to the type of the word.
 *
 * One thread runs, so each builtin has to behave as the load and store it
 * stands for.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define __atomic_store_n(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#endif

enum Color { RED, GREEN = 5, BLUE = 9 };

struct Node {
  int pad[3];
  int count;
  unsigned flags;
  struct Node* next;
  enum Color color;
};

/* `far` lies 2404 bytes into the struct, past the 12-bit offset of swpa and fada. */
struct Far {
  int near;
  int pad[600];
  int far;
};

static int g_int = 10;
static unsigned g_uint;
static struct Node g_node;
static int g_array[4];
static struct Node* g_head;
static struct Far g_far;
static unsigned short g_wide = 65535;
static unsigned char g_small = 200;
static signed char g_negative = -3;
static short g_deep = -30000;

static int next_value(void) {
  static int n = 100;
  n += 1;
  return n;
}

static int* pick(int* a, int* b, int first) { return first ? a : b; }

static int swap_returned(int* p, int v) { return __atomic_exchange_n(p, v); }

int main(void) {
  /* A global int. */
  if (__atomic_load_n(&g_int) != 10) return 1;
  if (__atomic_exchange_n(&g_int, 20) != 10 || g_int != 20) return 2;
  if (__atomic_fetch_add(&g_int, 5) != 20 || g_int != 25) return 3;
  __atomic_store_n(&g_int, -7);
  if (g_int != -7) return 4;
  if (__atomic_fetch_add(&g_int, -3) != -7 || __atomic_load_n(&g_int) != -10) return 5;

  /* Unsigned addition wraps. */
  g_uint = 0xFFFFFFFFu;
  if (__atomic_fetch_add(&g_uint, 2u) != 0xFFFFFFFFu || g_uint != 1u) return 6;

  /* A local, with results that are thrown away. */
  int local = 3;
  if (__atomic_exchange_n(&local, 4) != 3 || local != 4) return 7;
  __atomic_fetch_add(&local, 1);
  (void)__atomic_exchange_n(&local, local + 10);
  __atomic_load_n(&local);
  if (local != 15) return 8;

  /* Members through a pointer and of a named struct, of every type. */
  struct Node node;
  struct Node* p = &node;
  node.count = 1;
  node.flags = 0x80000000u;
  node.next = 0;
  node.color = GREEN;
  if (__atomic_fetch_add(&p->count, 41) != 1 || node.count != 42) return 9;
  if (__atomic_exchange_n(&p->flags, 3u) != 0x80000000u || p->flags != 3u) return 10;
  if (__atomic_exchange_n(&p->next, p) != 0 || node.next != &node) return 11;
  if (__atomic_load_n(&p->next) != p) return 12;
  if (__atomic_exchange_n(&p->color, BLUE) != GREEN || node.color != BLUE) return 13;
  __atomic_store_n(&node.color, RED);
  if (__atomic_load_n(&node.color) != RED) return 14;
  if (__atomic_fetch_add(&node.count, 1) != 42 || __atomic_load_n(&g_node.count) != 0) return 15;
  __atomic_store_n(&g_node.next, &node);
  if (g_node.next->count != 43) return 16;

  /* Array elements with constant and computed indices, and the array itself. */
  int idx = 2;
  __atomic_store_n(&g_array[3], 30);
  __atomic_store_n(&g_array[idx], 20);
  __atomic_store_n(g_array, 1);
  if (__atomic_fetch_add(&g_array[idx + 1], 3) != 30) return 17;
  if (g_array[3] != 33 || g_array[2] != 20 || g_array[0] != 1) return 18;
  int* q = g_array;
  if (__atomic_exchange_n(q + 1, 7) != 0 || __atomic_exchange_n(&q[1], 8) != 7) return 19;
  if (g_array[1] != 8) return 20;

  /* An int accessed as unsigned through a cast pointer. */
  if (__atomic_exchange_n((unsigned*)&p->count, 0xF0000000u) != 43u || node.count >= 0) return 21;

  /* Both arguments are calls. */
  if (__atomic_exchange_n(pick(&g_int, &local, 1), next_value()) != -10 || g_int != 101) return 22;
  if (__atomic_fetch_add(pick(&g_int, &local, 0), next_value()) != 15 || local != 117) return 23;

  /* The result replaces the value that was written, and a returned result. */
  int old = 5;
  old = __atomic_exchange_n(&g_int, old);
  if (old != 101 || g_int != 5) return 24;
  if (swap_returned(&g_int, 6) != 5 || g_int != 6) return 25;

  /* A lock that is busy three times, and a counter in a loop. */
  int lock = 1;
  int tries = 0;
  while (__atomic_exchange_n(&lock, 1) != 0) {
    tries++;
    if (tries == 3) __atomic_store_n(&lock, 0);
  }
  if (tries != 3 || lock != 1) return 26;
  int counter = 0;
  int sum = 0;
  for (int i = 0; i < 10; i++) sum += __atomic_fetch_add(&counter, i);
  if (counter != 45 || sum != 0 + 0 + 1 + 3 + 6 + 10 + 15 + 21 + 28 + 36) return 27;

  /* Pushing onto a list by exchanging its head. */
  struct Node a;
  struct Node b;
  a.next = __atomic_exchange_n(&g_head, &a);
  b.next = __atomic_exchange_n(&g_head, &b);
  if (g_head != &b || b.next != &a || a.next != 0) return 28;

  /* Offsets the instruction cannot hold, in a global and in this frame. */
  struct Far* f = &g_far;
  __atomic_store_n(&f->far, 9);
  if (__atomic_fetch_add(&f->far, 1) != 9 || __atomic_exchange_n(&f->far, 3) != 10) return 29;
  if (__atomic_load_n(&f->far) != 3 || g_far.far != 3 || g_far.near != 0) return 30;
  struct Far local_far;
  local_far.near = 1;
  local_far.far = 2;
  if (__atomic_fetch_add(&local_far.far, 40) != 2 || __atomic_exchange_n(&local_far.near, 7) != 1) return 31;
  if (local_far.far != 42 || local_far.near != 7) return 32;

  /* Narrow values widen to the word with their own signedness. */
  g_uint = 100000u;
  if (__atomic_fetch_add(&g_uint, g_wide) != 100000u || g_uint != 165535u) return 33;
  g_int = -70000;
  if (__atomic_fetch_add(&g_int, g_small) != -70000 || g_int != -69800) return 34;
  if (__atomic_fetch_add(&g_int, g_negative) != -69800 || g_int != -69803) return 35;
  if (__atomic_exchange_n(&g_int, g_deep) != -69803 || g_int != -30000) return 36;
  __atomic_store_n(&g_uint, g_negative);
  if (g_uint != 0xFFFFFFFDu) return 37;
  __atomic_store_n(&g_int, g_wide);
  if (g_int != 65535) return 38;
  return 0;
}
