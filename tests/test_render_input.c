/* Input-deck generation against golden text in tests/data/golden. */
#include "orcac_test_util.h"

#include <locale.h>

static const double k_h2[] = {0.0, 0.0, 0.0, 0.74, 0.0, 0.0};
static const int k_h2_z[] = {1, 1};
static const double k_water[] = {0.0, 0.0,     0.1173,  0.0, 0.7572,
                                 -0.4692, 0.0, -0.7572, -0.4692};
static const int k_water_z[] = {8, 1, 1};

static void check_golden(const char *dir, const char *name,
                         const struct ORCAParams *p, int n,
                         const double *pos, const int *z, const char *moinp) {
  size_t size = 0;
  uint8_t *msg = test_encode_params(p, &size);
  CHECK(msg != NULL);
  size_t needed = 0;
  /* A size query with no buffer reports the length and fails. */
  CHECK(orcac_render_input(msg, size, n, pos, z, moinp, NULL, 0, &needed) ==
        -1);
  CHECK(needed > 0);
  char *buf = malloc(needed + 1);
  CHECK(orcac_render_input(msg, size, n, pos, z, moinp, buf, needed + 1,
                           &needed) == 0);
  char *path = test_path(dir, name);
  char *want = test_read_file(path, NULL);
  if (strcmp(buf, want) != 0) {
    fprintf(stderr, "golden mismatch for %s\n--- got ---\n%s--- want ---\n%s",
            name, buf, want);
    ++g_failures;
  }
  free(path);
  free(want);
  free(buf);
  free(msg);
}

static void check_rejected(const struct ORCAParams *p, int n,
                           const double *pos, const int *z,
                           const char *needle) {
  size_t size = 0;
  uint8_t *msg = test_encode_params(p, &size);
  char buf[4096];
  size_t needed = 0;
  CHECK(orcac_render_input(msg, size, n, pos, z, NULL, buf, sizeof(buf),
                           &needed) == -1);
  if (!strstr(orcac_last_error(), needle)) {
    fprintf(stderr, "expected '%s' in '%s'\n", needle, orcac_last_error());
    ++g_failures;
  }
  free(msg);
}

/* Every coordinate in the deck reads back as the exact binary64 value the
 * caller passed, including ones that ten fixed decimals would round. */
static void check_coordinates_round_trip(void) {
  const double coords[6] = {0.740000000021,
                            0.0,
                            1.2e-13,
                            nextafter(0.740000000021, 1.0),
                            -1.2345678901234567,
                            19.314159265358979};
  struct ORCAParams p = test_params_defaults();
  p.method = test_text("HF");
  p.basis = test_text("STO-3G");
  size_t size = 0;
  uint8_t *msg = test_encode_params(&p, &size);
  char deck[4096];
  size_t needed = 0;
  CHECK(orcac_render_input(msg, size, 2, coords, k_h2_z, NULL, deck,
                           sizeof(deck), &needed) == 0);
  free(msg);
  const char *data = strstr(deck, "* xyz 0 1\n");
  CHECK(data != NULL);
  if (!data)
    return;
  data += strlen("* xyz 0 1\n");
  for (int i = 0; i < 2; ++i) {
    char element[8];
    int used = 0;
    CHECK(sscanf(data, "%7s%n", element, &used) == 1);
    CHECK(strcmp(element, "H") == 0);
    data += used;
    for (int j = 0; j < 3; ++j) {
      char *end = NULL;
      const double value = strtod(data, &end);
      CHECK(end != data);
      if (value != coords[3 * i + j]) {
        fprintf(stderr, "coordinate %d of atom %d: wrote %.17g, read %.17g\n",
                j, i, coords[3 * i + j], value);
        ++g_failures;
      }
      data = end;
    }
  }
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s GOLDEN_DIR\n", argv[0]);
    return 2;
  }
  const char *dir = argv[1];

  struct ORCAParams p = test_params_defaults();
  p.method = test_text("HF");
  p.basis = test_text("def2-SVP");
  p.keywords = test_text("TightSCF");
  check_golden(dir, "h2_minimal.inp", &p, 2, k_h2, k_h2_z, NULL);

  p = test_params_defaults();
  p.method = test_text("PBE0");
  p.basis = test_text("def2-TZVP");
  p.keywords = test_text("  D4 RIJCOSX\tdef2/J ");
  p.nprocs = 4;
  p.maxcoreMb = 2000;
  check_golden(dir, "water_pal_moread.inp", &p, 3, k_water, k_water_z,
               "orcac_guess.gbw");

  p = test_params_defaults();
  p.method = test_text("r2SCAN-3c");
  p.keywords = test_text("\n%scf\n  MaxIter 300\nend\n\n");
  p.maxcoreMb = 0;
  check_golden(dir, "water_verbatim_block.inp", &p, 3, k_water, k_water_z,
               NULL);

  p = test_params_defaults();
  p.method = test_text("UHF");
  p.basis = test_text("def2-SVP");
  p.keywords = test_text("engrad TightSCF");
  p.charge = 1;
  p.multiplicity = 2;
  check_golden(dir, "h2_cation_engrad_given.inp", &p, 2, k_h2, k_h2_z, NULL);

  check_coordinates_round_trip();

  /* The deck does not depend on the host's LC_NUMERIC. */
  const char *comma = test_comma_locale();
  if (comma) {
    printf("rendering under %s\n", comma);
    p = test_params_defaults();
    p.method = test_text("HF");
    p.basis = test_text("def2-SVP");
    p.keywords = test_text("TightSCF");
    check_golden(dir, "h2_minimal.inp", &p, 2, k_h2, k_h2_z, NULL);
    setlocale(LC_NUMERIC, "C");
  }

  /* Configurations that cannot run are refused before any process starts. */
  p = test_params_defaults();
  check_rejected(&p, 2, k_h2, k_h2_z, "method is required");
  p.method = test_text("HF\nSTO-3G");
  check_rejected(&p, 2, k_h2, k_h2_z, "line break");
  p = test_params_defaults();
  p.method = test_text("HF");
  p.multiplicity = 0;
  check_rejected(&p, 2, k_h2, k_h2_z, "multiplicity");
  p = test_params_defaults();
  p.method = test_text("HF");
  p.nprocs = 0;
  check_rejected(&p, 2, k_h2, k_h2_z, "nprocs");
  p = test_params_defaults();
  p.method = test_text("HF");
  p.timeoutS = -1.0;
  check_rejected(&p, 2, k_h2, k_h2_z, "timeoutS");
  p = test_params_defaults();
  p.method = test_text("HF");
  const int bad_z[] = {1, 119};
  check_rejected(&p, 2, k_h2, bad_z, "no element symbol");
  const double nan_pos[] = {0.0, 0.0, 0.0, NAN, 0.0, 0.0};
  check_rejected(&p, 2, nan_pos, k_h2_z, "not finite");

  /* moinp stands inside quotes in the deck: a quote, a backslash or a control
   * character would end the string or add a directive. */
  {
    static const char *const bad_moinp[] = {"a\"b.gbw", "a\\b.gbw", "a\nb.gbw",
                                            "a\tb.gbw"};
    p = test_params_defaults();
    p.method = test_text("HF");
    p.basis = test_text("def2-SVP");
    size_t size = 0;
    uint8_t *msg = test_encode_params(&p, &size);
    for (size_t i = 0; i < sizeof(bad_moinp) / sizeof(bad_moinp[0]); ++i) {
      char deck[1024];
      size_t deck_len = 0;
      CHECK(orcac_render_input(msg, size, 2, k_h2, k_h2_z, bad_moinp[i], deck,
                               sizeof(deck), &deck_len) == -1);
      CHECK(strstr(orcac_last_error(), "moinp must be one pathname") != NULL);
    }
    free(msg);
  }

  /* Not a Cap'n Proto message. */
  char buf[64];
  size_t needed = 0;
  CHECK(orcac_render_input("abc", 3, 2, k_h2, k_h2_z, NULL, buf, sizeof(buf),
                           &needed) == -1);

  return test_finish_main("render_input");
}
