/* 探针：确认对齐属性的合法写法（属性必须先于 typedef 名生效）。 */

#if defined(_MSC_VER)
#  define STFS_ALIGN8 __declspec(align(8))
#elif defined(__GNUC__) || defined(__clang__)
#  define STFS_ALIGN8 __attribute__((aligned(8)))
#else
#  define STFS_ALIGN8
#endif

typedef struct a { int x; } STFS_ALIGN8 a_t;
typedef STFS_ALIGN8 struct b { int x; } b_t;
typedef struct c { int x; } STFS_ALIGN8 c_t;

_Static_assert(_Alignof(a_t) == 8, "a_t");
_Static_assert(sizeof(a_t) == 8, "a_t size");
_Static_assert(_Alignof(b_t) == 8, "b_t");
_Static_assert(_Alignof(c_t) == 8, "c_t");
_Static_assert(sizeof(c_t) == 8, "c_t size");

int main(void) { return 0; }
