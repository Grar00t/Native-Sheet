/* Internal helpers shared by the function implementation files. */
#ifndef NS_FN_H
#define NS_FN_H

#include "ns_core.h"


#define FN(name) static NsValue name(NsEval *e, int argc, NsValue *argv)
#define LAZYFN(name) static NsValue name(NsEval *e, int argc, NsNode **args)

#define S_(n) ((uint32_t)((n) >= 32 ? 0xFFFFFFFFu : ((1u << (n)) - 1u)))
#define SALL 0xFFFFFFFFu
#define R_(i) (1u << (i))

#define HAS(i) (argc > (i) && argv[i].t != NV_MISSING)

#define NUM(i, v)                                                       \
    double v;                                                           \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        if (!ns_to_num(e, argv[i], &v, &e_)) return nv_err(e_);         \
    } while (0)

#define ONUM(i, v, d)                                                   \
    double v = (d);                                                     \
    do {                                                                \
        if (HAS(i)) {                                                   \
            NsErr e_ = NE_VALUE;                                        \
            if (!ns_to_num(e, argv[i], &v, &e_)) return nv_err(e_);     \
        }                                                               \
    } while (0)

#define INT(i, v)                                                       \
    long long v;                                                        \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        if (!ns_to_int(e, argv[i], &v, &e_)) return nv_err(e_);         \
    } while (0)

#define OINT(i, v, d)                                                   \
    long long v = (d);                                                  \
    do {                                                                \
        if (HAS(i)) {                                                   \
            NsErr e_ = NE_VALUE;                                        \
            if (!ns_to_int(e, argv[i], &v, &e_)) return nv_err(e_);     \
        }                                                               \
    } while (0)

#define BOOLV(i, v)                                                     \
    bool v;                                                             \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        if (!ns_to_bool(e, argv[i], &v, &e_)) return nv_err(e_);        \
    } while (0)

#define OBOOL(i, v, d)                                                  \
    bool v = (d);                                                       \
    do {                                                                \
        if (HAS(i)) {                                                   \
            NsErr e_ = NE_VALUE;                                        \
            if (!ns_to_bool(e, argv[i], &v, &e_)) return nv_err(e_);    \
        }                                                               \
    } while (0)

#define STR(i, v)                                                       \
    NsStr *v;                                                           \
    do {                                                                \
        NsErr e_ = NE_VALUE;                                            \
        v = ns_to_str(e, argv[i], &e_);                                 \
        if (!v) return nv_err(e_);                                      \
    } while (0)

#define OSTR(i, v, d)                                                   \
    NsStr *v = NULL;                                                    \
    do {                                                                \
        if (HAS(i)) {                                                   \
            NsErr e_ = NE_VALUE;                                        \
            v = ns_to_str(e, argv[i], &e_);                             \
            if (!v) return nv_err(e_);                                  \
        } else {                                                        \
            v = ns_str_new(e->arena, (d), strlen(d));                   \
        }                                                               \
    } while (0)

static inline NsValue num_or_err(double x) { return isfinite(x) ? nv_num(x) : nv_err(NE_NUM); }
#define RET(x) return num_or_err(x)

/* ---- numeric collection (SUM-style argument rules) ---- */

enum {
    NC_DEFAULT = 0,
    NC_A       = 1, /* "A" variants: text in ranges counts as 0, logicals as 0/1 */
    NC_NOERR   = 2  /* skip errors instead of failing (AGGREGATE option 6) */
};

typedef struct NumList {
    double *v;
    size_t  n, cap;
} NumList;

void   nl_push(NumList *l, double x);
void   nl_free(NumList *l);
/* Collects numbers; returns NE_NONE or the first error. */
NsErr  ns_collect_numbers(NsEval *e, int argc, NsValue *argv, int mode, NumList *out);
int    ns_cmp_double(const void *a, const void *b);

/* ---- criteria (COUNTIF family, database functions) ---- */

typedef struct NsCriteria {
    char    op[3];   /* "=", "<>", "<", "<=", ">", ">=" */
    bool    is_num;
    double  num;
    NsStr  *text;
    bool    wildcard;
    bool    is_bool;
    bool    bval;
    bool    is_err;
    uint8_t err;
    bool    match_blank; /* "" or "=" */
} NsCriteria;

void ns_criteria_parse(NsEval *e, NsValue v, NsCriteria *c);
bool ns_criteria_match(const NsCriteria *c, NsValue v);

/* ---- array helpers ---- */

NsArray *ns_arg_array(NsEval *e, NsValue v, NsErr *err);   /* refs/scalars -> array */
NsValue  ns_array_or_scalar(NsArray *a);                    /* 1x1 -> scalar */
/* Value at (r,c) of v viewed with shape rows x cols (scalars broadcast). */
NsValue  ns_shape_at(NsValue v, uint32_t r, uint32_t c);
bool     ns_is_vector(NsArray *a);

/* Values of an argument as a flat list in row-major order (refs materialised). */
NsArray *ns_flatten(NsEval *e, NsValue v, NsErr *err);

/* Function tables (one per implementation file). */
extern const NsFunc ns_fn_math[];
extern const size_t ns_fn_math_count;
extern const NsFunc ns_fn_stat[];
extern const size_t ns_fn_stat_count;
extern const NsFunc ns_fn_text[];
extern const size_t ns_fn_text_count;
extern const NsFunc ns_fn_date[];
extern const size_t ns_fn_date_count;
extern const NsFunc ns_fn_lookup[];
extern const size_t ns_fn_lookup_count;
extern const NsFunc ns_fn_logic[];
extern const size_t ns_fn_logic_count;
extern const NsFunc ns_fn_fin[];
extern const size_t ns_fn_fin_count;
extern const NsFunc ns_fn_eng[];
extern const size_t ns_fn_eng_count;

/* Shared numeric routines (fn_stat.c) used by other files. */
double ns_norm_s_cdf(double z);
double ns_norm_s_inv(double p);
double ns_gamma_p(double a, double x);   /* regularised lower incomplete gamma */
double ns_beta_i(double a, double b, double x); /* regularised incomplete beta */
double ns_t_cdf(double t, double df);
double ns_f_cdf(double f, double d1, double d2);
double ns_chisq_cdf(double x, double df);

/* Conditional aggregation shared by the *IF and *IFS functions (fn_math.c). */
typedef struct IfsAcc {
    double sum, count, min, max;
    bool   any;
} IfsAcc;
NsValue ns_ifs_aggregate(NsEval *e, NsValue target, int npairs, NsValue *pairs, IfsAcc *acc);
NsValue ns_averageif(NsEval *e, int argc, NsValue *argv);

/* Date helpers (fn_date.c) used by financial functions. */
double ns_yearfrac(double start, double end, int basis, bool *ok);

#endif
