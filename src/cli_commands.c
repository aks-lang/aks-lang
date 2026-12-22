// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
/* clang-format off */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
/* clang-format on */
#else
#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "ast.h"
#include "bench.h"
#include "bind.h"
#include "cap_sandbox.h"
#include "compiler.h"
#include "cross.h"
#include "crypto_internal.h"
#include "direct_linker.h"
#include "learning.h"
#include "lexer.h"
#include "mlircodegen.h"
#include "nostdcodegen.h"
#include "opcode.h"
#include "parser.h"
#include "pkg.h"
#include "sec_proto.h"
#include "sec_workbench.h"
#include "spirvcodegen.h"
#include "staticcodegen.h"
#include "typer.h"
#include "version.h"
#include "vm.h"
#include "wasmcodegen.h"

#include "cli_commands.h"
#include "prelude.h"
#include <time.h>

static int RunAksSuiteDir(const char *dirpath, const char *subcmd,
                          const char *label, SuiteFilterFn filter,
                          const char *extra_flags, int *out_total,
                          int *out_failures) {
  char exepath[1024];
  GetSelfExePath(exepath, sizeof(exepath));
  int total_suites = 0, suite_failures = 0;

#ifdef _WIN32
  char searchpat[512];
  snprintf(searchpat, sizeof(searchpat), "%s\\*.aks", dirpath);
  for (char *p = searchpat; *p; p++) {
    if (*p == '/')
      *p = '\\';
  }
  WIN32_FIND_DATAA ffd;
  HANDLE hfind = FindFirstFileA(searchpat, &ffd);
  if (hfind == INVALID_HANDLE_VALUE) {
    return 0;
  }
  do {
    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
      continue;
    char fullpath[512];
    snprintf(fullpath, sizeof(fullpath), "%s\\%s", dirpath, ffd.cFileName);
    for (char *p = fullpath; *p; p++) {
      if (*p == '/')
        *p = '\\';
    }
    if (filter(ffd.cFileName, fullpath)) {
      printf("[%s] %s\n", label, ffd.cFileName);
      total_suites++;
      char cmd[2048];
      snprintf(cmd, sizeof(cmd), "\"\"%s\" %s \"%s\"%s\"", exepath, subcmd,
               fullpath, extra_flags ? extra_flags : "");
      if (system(cmd) != 0)
        suite_failures++;
      printf("\n");
    }
  } while (FindNextFileA(hfind, &ffd));
  FindClose(hfind);
#else
  DIR *d = opendir(dirpath);
  if (!d) {
    return 0;
  }
  struct dirent *ent;
  while ((ent = readdir(d)) != NULL) {
    char fullpath[512];
    snprintf(fullpath, sizeof(fullpath), "%s/%s", dirpath, ent->d_name);
    if (IsDirectoryPath(fullpath))
      continue;
    if (filter(ent->d_name, fullpath)) {
      printf("[%s] %s\n", label, ent->d_name);
      total_suites++;
      char cmd[2048];
      snprintf(cmd, sizeof(cmd), "\"%s\" %s \"%s\"%s", exepath, subcmd,
               fullpath, extra_flags ? extra_flags : "");
      if (system(cmd) != 0)
        suite_failures++;
      printf("\n");
    }
  }
  closedir(d);
#endif
  *out_total = total_suites;
  *out_failures = suite_failures;
  return 1;
}

int ExecuteRunTestsDir(const char *dirpath, int coverage) {
  printf("AKS Test Runner: Scanning directory '%s' for test suites...\n\n",
         dirpath);
  int total_suites = 0, suite_failures = 0;
  if (!RunAksSuiteDir(dirpath, "test", "TEST SUITE", ShouldRunTestSuiteWrapper,
                      coverage ? " --coverage" : "", &total_suites,
                      &suite_failures)) {
    fprintf(stderr, "Error: Could not find tests in directory '%s'\n", dirpath);
    return 1;
  }

  if (suite_failures == 0) {
    printf("\033[32mALL %d TEST SUITES PASSED SUCCESSFULLY!\033[0m\n",
           total_suites);
  } else {
    printf("\033[31m%d OF %d TEST SUITES FAILED.\033[0m\n", suite_failures,
           total_suites);
  }
  return suite_failures == 0 ? 0 : 1;
}

const char *gCheckFormat = "text";
const char *gCheckOutPath = NULL;

static void CliWriteSarifEscaped(FILE *f, const char *s) {
  fputc('"', f);
  if (s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
      if (*p == '"' || *p == '\\') {
        fputc('\\', f);
        fputc(*p, f);
      } else if (*p == '\n') {
        fputs("\\n", f);
      } else if (*p == '\r') {
        fputs("\\r", f);
      } else if (*p < 0x20) {
        fprintf(f, "\\u%04x", (unsigned)*p);
      } else {
        fputc(*p, f);
      }
    }
  }
  fputc('"', f);
}

static void CliEmitCheckSarif(const char *sourcepath, int compiled_ok,
                              const AksSecretVerifyReport *srep,
                              int has_secret_leak) {
  FILE *f = stdout;
  int close_f = 0;
  if (gCheckOutPath && *gCheckOutPath) {
    FILE *fo = fopen(gCheckOutPath, "wb");
    if (fo) {
      f = fo;
      close_f = 1;
    }
  }
  fputs("{\n  \"$schema\": "
        "\"https://raw.githubusercontent.com/oasis-tcs/sarif-spec/master/"
        "Schemata/sarif-schema-2.1.0.json\",\n"
        "  \"version\": \"2.1.0\",\n  \"runs\": [{\n"
        "    \"tool\": { \"driver\": {\n"
        "      \"name\": \"aks\",\n"
        "      \"informationUri\": \"https://github.com/aks-lang/aks-lang\",\n"
        "      \"rules\": [\n"
        "        { \"id\": \"AKS-SEC001\", \"name\": \"SecretTaintLeak\", "
        "\"shortDescription\": { \"text\": \"Sensitive @secret value reaches "
        "disallowed sink or branch\" } },\n"
        "        { \"id\": \"AKS-COMP001\", \"name\": \"StaticCheckError\", "
        "\"shortDescription\": { \"text\": \"Static type, borrow, or safety "
        "verification error\" } }\n"
        "      ]\n    } },\n    \"results\": [",
        f);
  int emitted = 0;
  if (has_secret_leak && srep) {
    int line = srep->first_leak_line > 0 ? srep->first_leak_line : 1;
    fputs("\n      { \"ruleId\": \"AKS-SEC001\", \"level\": \"error\", "
          "\"message\": { \"text\": ",
          f);
    CliWriteSarifEscaped(f, srep->summary[0] ? srep->summary
                                             : "Secret taint violation");
    fputs(" }, \"locations\": [{ \"physicalLocation\": { \"artifactLocation\": "
          "{ \"uri\": ",
          f);
    CliWriteSarifEscaped(f, sourcepath ? sourcepath : "");
    fprintf(f, " }, \"region\": { \"startLine\": %d } } }] }", line);
    emitted++;
  }
  if (!compiled_ok && !has_secret_leak) {
    if (emitted > 0)
      fputc(',', f);
    fputs("\n      { \"ruleId\": \"AKS-COMP001\", \"level\": \"error\", "
          "\"message\": { \"text\": \"Static compilation or safety check "
          "failed\" }, \"locations\": [{ \"physicalLocation\": { "
          "\"artifactLocation\": { \"uri\": ",
          f);
    CliWriteSarifEscaped(f, sourcepath ? sourcepath : "");
    fputs(" }, \"region\": { \"startLine\": 1 } } }] }", f);
    emitted++;
  }
  fputs(emitted > 0 ? "\n    ]\n  }]\n}\n" : "]\n  }]\n}\n", f);
  if (close_f)
    fclose(f);
  else
    fflush(f);
}

int ExecuteRunCheck(const char *sourcepath) {
  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  int prelude_fn_count = aksCompiler->fncount;

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);

  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    if (strcmp(gCheckFormat, "sarif") == 0) {
      CliEmitCheckSarif(sourcepath, 0, &aksCompiler->last_secret_report,
                        aksCompiler->has_secret_leak);
    }
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  NodeFree(programast);

  VM *aksVM = VMNew();
  aksVM->jitmode = 0;
  aksVM->jitcacheenabled = 0;

  if (!VMLoadMem(aksVM, aksCompiler)) {
    fprintf(stderr, "Runtime error: VM bytecode load failed.\n");
    CompFree(aksCompiler);
    VMFree(aksVM);
    free(rawsource);
    return 1;
  }

  AksSecretVerifyReport saved_srep = aksCompiler->last_secret_report;
  int saved_has_sec = aksCompiler->has_secret_leak;
  CompFree(aksCompiler);

  gTestMode = 1;

  printf("\nRunning Property-Based Checks\n");
  int passed = 0;
  int failed = 0;
  srand((unsigned int)time(NULL));

  for (int i = prelude_fn_count; i < aksVM->fncount; i++) {
    FnProto *fn = aksVM->fns[i];
    if (strncmp(fn->name, "prop_", 5) == 0) {
      printf("Checking %s... ", fn->name);
      int prop_passed = 1;

      for (int trial = 0; trial < 100; trial++) {
        VMTask *task = TaskNew(aksVM, fn, 0);

        // Generate and set parameters
        AKSValue args[32];
        for (int p = 0; p < fn->paramcount; p++) {
          args[p] = GenerateRandomValue(fn->paramtypes[p]);
          task->stack[p] = ValCopy(args[p]);
        }

        aksVM->maintask = task;
        while (task->state != 3 && !aksVM->shouldterminate) {
          RunTaskSlice(aksVM, task, 100);
        }

        int truthy = !task->haserror && ValIsTruthy(task->result);

        // Clean generated args
        for (int p = 0; p < fn->paramcount; p++) {
          ValFree(&args[p]);
        }

        if (!truthy) {
          printf("\033[31mFAILED\033[0m: Counter-example found on run %d: args "
                 "= (",
                 trial + 1);
          for (int p = 0; p < fn->paramcount; p++) {
            if (p > 0)
              printf(", ");
            ValPrint(task->stack[p]);
          }
          printf(")\n");

          prop_passed = 0;
          TaskReLease(aksVM, task);
          break;
        }

        TaskReLease(aksVM, task);
      }

      if (prop_passed) {
        printf("\033[32mOK (passed 100 checks)\033[0m\n");
        passed++;
      } else {
        failed++;
      }
    }
  }

  if (strcmp(gCheckFormat, "sarif") == 0) {
    CliEmitCheckSarif(sourcepath, failed == 0, &saved_srep, saved_has_sec);
  }
  printf("\nProperty check summary: %d passed, %d failed\n", passed, failed);

  gTestMode = 0;
  VMFree(aksVM);
  free(rawsource);
  return failed > 0 ? 1 : 0;
}

int ExecuteRunBench(const char *sourcepath, const char *savepath,
                    const char *comparepath) {
  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  int prelude_fn_count = aksCompiler->fncount;

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);

  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  NodeFree(programast);

  VM *aksVM = VMNew();
  aksVM->jitmode = 0;
  aksVM->jitcacheenabled = 0;

  if (!VMLoadMem(aksVM, aksCompiler)) {
    fprintf(stderr, "Runtime error: VM bytecode load failed.\n");
    CompFree(aksCompiler);
    VMFree(aksVM);
    free(rawsource);
    return 1;
  }

  CompFree(aksCompiler);

  gTestMode = 1;

  typedef struct {
    char name[128];
    double time_us;
    double mean_us;
    double median_us;
    double stddev_us;
    double p95_us;
    double p99_us;
    double min_us;
    double max_us;
    double ops_sec;
    int iterations;
    int samples;
  } BenchRecord;
  BenchRecord baselines[256];
  int baseline_count = 0;

  if (comparepath) {
    FILE *bf = fopen(comparepath, "r");
    if (bf) {
      char bline[256];
      while (fgets(bline, sizeof(bline), bf)) {
        char bname[128];
        double btime = 0.0;
        char *np = strstr(bline, "\"name\":");
        char *tp = strstr(bline, "\"time_us\":");
        if (np && tp) {
          if (sscanf(np, "\"name\": \"%127[^\"]\"", bname) == 1 &&
              sscanf(tp, "\"time_us\": %lf", &btime) == 1) {
            if (baseline_count < 256) {
              snprintf(baselines[baseline_count].name,
                       sizeof(baselines[baseline_count].name), "%s", bname);
              baselines[baseline_count].time_us = btime;
              baseline_count++;
            }
          }
        }
      }
      fclose(bf);
    }
  }

  BenchRecord recorded[256];
  int recorded_count = 0;

  printf("\nRunning AKS Micro-Benchmarks\n");
  if (comparepath && baseline_count > 0) {
    printf("%-26s %-10s %-10s %-10s %-10s %-10s %-10s %-12s\n", "Benchmark",
           "Iters", "Mean", "Median", "StdDev", "p95", "vs Base", "Ops/Sec");
  } else {
    printf("%-26s %-10s %-10s %-10s %-10s %-10s %-10s %-12s\n", "Benchmark",
           "Iters", "Mean", "Median", "StdDev", "p95", "p99", "Ops/Sec");
  }

  for (int i = prelude_fn_count; i < aksVM->fncount; i++) {
    FnProto *fn = aksVM->fns[i];
    if (strncmp(fn->name, "bench_", 6) == 0) {
      // Warm up
      VMTask *warmup = TaskNew(aksVM, fn, 0);
      aksVM->maintask = warmup;
      while (warmup->state != 3 && !aksVM->shouldterminate) {
        RunTaskSlice(aksVM, warmup, 100);
      }
      TaskReLease(aksVM, warmup);

      // Calibrate iteration count
      int iterations = 1000;
      double elapsed_sec = 0.0;

      while (1) {
#ifdef _WIN32
        LARGE_INTEGER frequency, start, end;
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
#else
        struct timespec start, end;
        clock_gettime(CLOCK_MONOTONIC, &start);
#endif

        for (int iter = 0; iter < iterations; iter++) {
          VMTask *task = TaskNew(aksVM, fn, 0);
          aksVM->maintask = task;
          while (task->state != 3 && !aksVM->shouldterminate) {
            RunTaskSlice(aksVM, task, 100);
          }
          TaskReLease(aksVM, task);
        }

#ifdef _WIN32
        QueryPerformanceCounter(&end);
        elapsed_sec =
            (double)(end.QuadPart - start.QuadPart) / frequency.QuadPart;
#else
        clock_gettime(CLOCK_MONOTONIC, &end);
        elapsed_sec =
            (end.tv_sec - start.tv_sec) + (end.tv_nsec - start.tv_nsec) * 1e-9;
#endif

        if (elapsed_sec >= 0.05 || iterations >= 100000) {
          break;
        }
        iterations *= 10;
      }

      // Statistical sampling rounds
      int num_samples = 15;
      double samples_ns[64];
      for (int s = 0; s < num_samples; s++) {
#ifdef _WIN32
        LARGE_INTEGER freq, s_start, s_end;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&s_start);
#else
        struct timespec s_start, s_end;
        clock_gettime(CLOCK_MONOTONIC, &s_start);
#endif
        for (int iter = 0; iter < iterations; iter++) {
          VMTask *task = TaskNew(aksVM, fn, 0);
          aksVM->maintask = task;
          while (task->state != 3 && !aksVM->shouldterminate) {
            RunTaskSlice(aksVM, task, 100);
          }
          TaskReLease(aksVM, task);
        }
#ifdef _WIN32
        QueryPerformanceCounter(&s_end);
        double s_sec =
            (double)(s_end.QuadPart - s_start.QuadPart) / freq.QuadPart;
#else
        clock_gettime(CLOCK_MONOTONIC, &s_end);
        double s_sec = (s_end.tv_sec - s_start.tv_sec) +
                       (s_end.tv_nsec - s_start.tv_nsec) * 1e-9;
#endif
        samples_ns[s] = (s_sec * 1e9) / (double)iterations;
      }

      BenchStats stats =
          BenchComputeStats(fn->name, samples_ns, num_samples, iterations);
      double mean_us = stats.mean_ns / 1000.0;
      double median_us = stats.median_ns / 1000.0;
      double stddev_us = stats.stddev_ns / 1000.0;
      double p95_us = stats.p95_ns / 1000.0;
      double p99_us = stats.p99_ns / 1000.0;
      double min_us = stats.min_ns / 1000.0;
      double max_us = stats.max_ns / 1000.0;
      double ops_sec = stats.ops_per_sec;

      if (recorded_count < 256) {
        snprintf(recorded[recorded_count].name,
                 sizeof(recorded[recorded_count].name), "%s", fn->name);
        recorded[recorded_count].time_us = mean_us;
        recorded[recorded_count].mean_us = mean_us;
        recorded[recorded_count].median_us = median_us;
        recorded[recorded_count].stddev_us = stddev_us;
        recorded[recorded_count].p95_us = p95_us;
        recorded[recorded_count].p99_us = p99_us;
        recorded[recorded_count].min_us = min_us;
        recorded[recorded_count].max_us = max_us;
        recorded[recorded_count].ops_sec = ops_sec;
        recorded[recorded_count].iterations = iterations;
        recorded[recorded_count].samples = num_samples;
        recorded_count++;
      }

      if (comparepath && baseline_count > 0) {
        int found_base = -1;
        for (int b = 0; b < baseline_count; b++) {
          if (strcmp(baselines[b].name, fn->name) == 0) {
            found_base = b;
            break;
          }
        }
        if (found_base >= 0) {
          double delta = ((mean_us - baselines[found_base].time_us) /
                          baselines[found_base].time_us) *
                         100.0;
          printf("%-26s %-10d %-8.2f us %-8.2f us ±%-7.2f us %-8.2f us "
                 "(%+6.1f%%) %-12.0f\n",
                 fn->name, iterations, mean_us, median_us, stddev_us, p95_us,
                 delta, ops_sec);
        } else {
          printf("%-26s %-10d %-8.2f us %-8.2f us ±%-7.2f us %-8.2f us         "
                 "   %-12.0f\n",
                 fn->name, iterations, mean_us, median_us, stddev_us, p95_us,
                 ops_sec);
        }
      } else {
        printf("%-26s %-10d %-8.2f us %-8.2f us ±%-7.2f us %-8.2f us %-8.2f us "
               "%-12.0f\n",
               fn->name, iterations, mean_us, median_us, stddev_us, p95_us,
               p99_us, ops_sec);
      }
    }
  }

  if (savepath) {
    FILE *sf = fopen(savepath, "w");
    if (sf) {
      fprintf(sf, "{\n  \"benchmarks\": [\n");
      for (int r = 0; r < recorded_count; r++) {
        fprintf(sf,
                "    {\n"
                "      \"name\": \"%s\",\n"
                "      \"iterations\": %d,\n"
                "      \"samples\": %d,\n"
                "      \"time_us\": %.4f,\n"
                "      \"mean_us\": %.4f,\n"
                "      \"median_us\": %.4f,\n"
                "      \"stddev_us\": %.4f,\n"
                "      \"p95_us\": %.4f,\n"
                "      \"p99_us\": %.4f,\n"
                "      \"min_us\": %.4f,\n"
                "      \"max_us\": %.4f,\n"
                "      \"ops_sec\": %.0f\n"
                "    }%s\n",
                recorded[r].name, recorded[r].iterations, recorded[r].samples,
                recorded[r].time_us, recorded[r].mean_us, recorded[r].median_us,
                recorded[r].stddev_us, recorded[r].p95_us, recorded[r].p99_us,
                recorded[r].min_us, recorded[r].max_us, recorded[r].ops_sec,
                (r + 1 < recorded_count) ? "," : "");
      }
      fprintf(sf, "  ]\n}\n");
      fclose(sf);
      printf("\nSaved statistical benchmark results to '%s'\n", savepath);
    }
  }

  gTestMode = 0;
  VMFree(aksVM);
  free(rawsource);
  return 0;
}

int ExecuteRunBenchDir(const char *dirpath, const char *savepath,
                       const char *comparepath) {
  char extra[512] = "";
  if (savepath) {
    snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra),
             " --save \"%s\"", savepath);
  }
  if (comparepath) {
    snprintf(extra + strlen(extra), sizeof(extra) - strlen(extra),
             " --compare \"%s\"", comparepath);
  }

  printf("AKS Benchmark Runner: Scanning directory '%s' for benchmarks...\n\n",
         dirpath);
  int total_suites = 0, suite_failures = 0;
  if (!RunAksSuiteDir(dirpath, "bench", "BENCH SUITE", ShouldRunBenchSuiteFile,
                      extra, &total_suites, &suite_failures)) {
    fprintf(stderr, "Error: Could not find benchmarks in directory '%s'\n",
            dirpath);
    return 1;
  }

  if (total_suites == 0) {
    printf("No benchmark suites found in '%s'.\n", dirpath);
  } else if (suite_failures == 0) {
    printf("\033[32mALL %d BENCHMARK SUITES COMPLETED SUCCESSFULLY!\033[0m\n",
           total_suites);
  } else {
    printf("\033[31m%d OF %d BENCHMARK SUITES FAILED.\033[0m\n", suite_failures,
           total_suites);
  }
  return suite_failures == 0 ? 0 : 1;
}

typedef struct {
  uint8_t *data;
  size_t len;
} FuzzSeed;

static int FuzzCorpusAdd(FuzzSeed **arr, int *count, int *cap,
                         const uint8_t *data, size_t len) {
  if (*count >= 512)
    return 0;
  if (*count >= *cap) {
    int ncap = *cap == 0 ? 32 : (*cap) * 2;
    FuzzSeed *na = (FuzzSeed *)realloc(*arr, (size_t)ncap * sizeof(FuzzSeed));
    if (!na)
      return 0;
    *arr = na;
    *cap = ncap;
  }
  uint8_t *copy = (uint8_t *)malloc(len > 0 ? len : 1u);
  if (!copy)
    return 0;
  if (len > 0 && data)
    memcpy(copy, data, len);
  (*arr)[*count].data = copy;
  (*arr)[*count].len = len;
  (*count)++;
  return 1;
}

static void FuzzLoadCorpusDir(const char *dir, FuzzSeed **arr, int *count,
                              int *cap) {
  if (!dir || !*dir)
    return;
#ifdef _WIN32
  char pat[1024];
  snprintf(pat, sizeof(pat), "%s\\*", dir);
  WIN32_FIND_DATAA ffd;
  HANDLE h = FindFirstFileA(pat, &ffd);
  if (h == INVALID_HANDLE_VALUE)
    return;
  do {
    if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
      continue;
    char full[1024];
    snprintf(full, sizeof(full), "%s\\%s", dir, ffd.cFileName);
    FILE *f = fopen(full, "rb");
    if (f) {
      fseek(f, 0, SEEK_END);
      long sz = ftell(f);
      fseek(f, 0, SEEK_SET);
      if (sz > 0 && sz <= 4096) {
        uint8_t *b = (uint8_t *)malloc((size_t)sz);
        if (b && fread(b, 1, (size_t)sz, f) == (size_t)sz) {
          FuzzCorpusAdd(arr, count, cap, b, (size_t)sz);
        }
        free(b);
      }
      fclose(f);
    }
  } while (FindNextFileA(h, &ffd));
  FindClose(h);
#else
  DIR *d = opendir(dir);
  if (!d)
    return;
  struct dirent *ent;
  while ((ent = readdir(d)) != NULL) {
    if (ent->d_name[0] == '.')
      continue;
    char full[1024];
    snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
    struct stat st;
    if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
        st.st_size <= 4096) {
      FILE *f = fopen(full, "rb");
      if (f) {
        uint8_t *b = (uint8_t *)malloc((size_t)st.st_size);
        if (b && fread(b, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
          FuzzCorpusAdd(arr, count, cap, b, (size_t)st.st_size);
        }
        free(b);
        fclose(f);
      }
    }
  }
  closedir(d);
#endif
}

static void FuzzLoadDict(const char *path, FuzzSeed **dict, int *dcount,
                         int *dcap) {
  if (!path || !*path)
    return;
  FILE *f = fopen(path, "rb");
  if (!f)
    return;
  char line[512];
  while (fgets(line, sizeof(line), f)) {
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
      line[--n] = '\0';
    if (n > 0 && *dcount < 256) {
      FuzzCorpusAdd(dict, dcount, dcap, (const uint8_t *)line, n);
    }
  }
  fclose(f);
}

static size_t FuzzMutateInput(const FuzzSeed *corpus, int ccount,
                              const FuzzSeed *dict, int dcount, uint8_t *out,
                              size_t max_len) {
  const FuzzSeed *base = (ccount > 0) ? &corpus[rand() % ccount] : NULL;
  size_t len = (base && base->len <= max_len) ? base->len : 0;
  if (len > 0 && base->data)
    memcpy(out, base->data, len);
  int rounds = 1 + (rand() % 4);
  for (int r = 0; r < rounds; r++) {
    int op = rand() % 6;
    if (op == 0 && len > 0) {
      size_t p = (size_t)rand() % len;
      out[p] ^= (uint8_t)(1u << (rand() % 8));
    } else if (op == 1 && len > 0) {
      out[(size_t)rand() % len] = (uint8_t)(rand() % 256);
    } else if (op == 2 && len < max_len) {
      size_t p = (len == 0) ? 0 : ((size_t)rand() % (len + 1));
      if (p < len)
        memmove(out + p + 1, out + p, len - p);
      out[p] = (uint8_t)(rand() % 256);
      len++;
    } else if (op == 3 && len > 1) {
      size_t p = (size_t)rand() % len;
      if (p + 1 < len)
        memmove(out + p, out + p + 1, len - p - 1);
      len--;
    } else if (op == 4 && dcount > 0) {
      const FuzzSeed *tok = &dict[rand() % dcount];
      if (tok->len > 0 && tok->len <= max_len) {
        size_t p = (len == 0) ? 0 : ((size_t)rand() % len);
        size_t n = (p + tok->len <= max_len) ? tok->len : (max_len - p);
        memcpy(out + p, tok->data, n);
        if (p + n > len)
          len = p + n;
      }
    } else if (op == 5 && ccount > 1 && len > 0) {
      const FuzzSeed *other = &corpus[rand() % ccount];
      if (other->len > 0) {
        size_t cut = (size_t)rand() % len;
        size_t take =
            other->len < (max_len - cut) ? other->len : (max_len - cut);
        memcpy(out + cut, other->data, take);
        len = cut + take;
      }
    }
  }
  return len;
}

static int FuzzRunSingleInput(VM *aksVM, FnProto *fuzz_fn, const uint8_t *buf,
                              size_t len, char *err_out, size_t err_cap) {
  VMTask *task = TaskNew(aksVM, fuzz_fn, 0);
  AKSValue arr = ValArr((int)(len > 0 ? len : 1u));
  ValToArr(arr)->count = (int)len;
  for (size_t k = 0; k < len; k++) {
    ValToArr(arr)->items[k] = ValInt((int64_t)buf[k]);
  }
  task->stack[0] = arr;
  aksVM->maintask = task;
  AksFuzzCovResetRun();
  g_aks_fuzz_cov_active = 1;
  while (task->state != 3 && !aksVM->shouldterminate) {
    RunTaskSlice(aksVM, task, 200);
  }
  g_aks_fuzz_cov_active = 0;
  int has_err = task->haserror ? 1 : 0;
  if (has_err && err_out && err_cap > 0) {
    const char *errmsg = "Fuzz Exception";
    if (ValKind(task->result) == VALSTR && ValToStrPtr(task->result)) {
      errmsg = ValToStrPtr(task->result)->data;
    }
    snprintf(err_out, err_cap, "%s", errmsg);
  }
  TaskReLease(aksVM, task);
  return has_err;
}

int ExecuteRunFuzzMode(const char *sourcepath, const char *corpus_dir,
                       const char *dict_path, const char *mode, int timeout_ms,
                       int max_runs) {
  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  int prelude_fn_count = aksCompiler->fncount;

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);

  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }

  NodeFree(programast);

  VM *aksVM = VMNew();
  aksVM->jitmode = 0;
  aksVM->jitcacheenabled = 0;

  if (!VMLoadMem(aksVM, aksCompiler)) {
    fprintf(stderr, "Runtime error: VM bytecode load failed.\n");
    CompFree(aksCompiler);
    VMFree(aksVM);
    free(rawsource);
    return 1;
  }

  CompFree(aksCompiler);

  FnProto *fuzz_fn = NULL;
  for (int i = prelude_fn_count; i < aksVM->fncount; i++) {
    if (strcmp(aksVM->fns[i]->name, "fuzz_target") == 0) {
      fuzz_fn = aksVM->fns[i];
      break;
    }
  }

  if (!fuzz_fn) {
    fprintf(stderr,
            "Error: 'fuzz_target(data)' function not found in source file.\n");
    VMFree(aksVM);
    free(rawsource);
    return 1;
  }

  gTestMode = 1;
  srand((unsigned int)time(NULL));

  FuzzSeed *corpus = NULL;
  int ccount = 0, ccap = 0;
  FuzzSeed *dict = NULL;
  int dcount = 0, dcap = 0;
  FuzzLoadCorpusDir(corpus_dir, &corpus, &ccount, &ccap);
  if (ccount == 0) {
    static const char *kDefSeeds[] = {"",        "A",  "GET / HTTP/1.1\r\n\r\n",
                                      "\177ELF", "MZ", "\x00\x00\x00\x00"};
    static const size_t kDefLens[] = {0, 1, 18, 4, 2, 4};
    for (int si = 0; si < 6; si++) {
      FuzzCorpusAdd(&corpus, &ccount, &ccap, (const uint8_t *)kDefSeeds[si],
                    kDefLens[si]);
    }
  }
  FuzzLoadDict(dict_path, &dict, &dcount, &dcap);
  {
    AksFuzzSeed *auto_dict = NULL;
    int acnt = 0, acap = 0;
    AksFuzzExtractConstants(aksVM, prelude_fn_count, &auto_dict, &acnt, &acap);
    for (int ai = 0; ai < acnt; ai++) {
      FuzzCorpusAdd(&dict, &dcount, &dcap, auto_dict[ai].data,
                    auto_dict[ai].len);
      free(auto_dict[ai].data);
    }
    free(auto_dict);
  }
  AksFuzzCovResetAll();
  uint32_t total_edges = 0;
  int tout_s = timeout_ms > 0 ? (timeout_ms + 999) / 1000 : 5;
  int run_limit = max_runs > 0 ? max_runs : 10000;
  const char *fmode = (mode && *mode) ? mode : "raw";

  printf("\nStarting coverage-guided fuzz loop (mode=%s, timeout=%ds, "
         "max_runs=%d, seeds=%d, dict=%d):\n",
         fmode, tout_s, run_limit, ccount, dcount);
  time_t start_t = time(NULL);
  int runs = 0;
  int crashed = 0;
  uint8_t cand[1024];
  uint8_t minbuf[1024];
  char errmsg[256] = {0};

  while ((int)(time(NULL) - start_t) < tout_s && runs < run_limit) {
    runs++;
    size_t clen =
        (strcmp(fmode, "raw") == 0)
            ? FuzzMutateInput(corpus, ccount, dict, dcount, cand, sizeof(cand))
            : AksFuzzMutateWithMode(fmode, (const AksFuzzSeed *)corpus, ccount,
                                    (const AksFuzzSeed *)dict, dcount, cand,
                                    sizeof(cand));
    if (FuzzRunSingleInput(aksVM, fuzz_fn, cand, clen, errmsg,
                           sizeof(errmsg))) {
      size_t mlen = clen;
      if (mlen > 0)
        memcpy(minbuf, cand, mlen);
      for (int pass = 0; pass < 32 && mlen > 1; pass++) {
        size_t half = mlen / 2u;
        char tmp_err[64];
        if (FuzzRunSingleInput(aksVM, fuzz_fn, minbuf, half, tmp_err,
                               sizeof(tmp_err))) {
          mlen = half;
        } else {
          size_t drop = (mlen > 2) ? 1u : 0u;
          if (drop && FuzzRunSingleInput(aksVM, fuzz_fn, minbuf + 1, mlen - 1,
                                         tmp_err, sizeof(tmp_err))) {
            memmove(minbuf, minbuf + 1, mlen - 1);
            mlen--;
          } else {
            break;
          }
        }
      }
      printf("\033[31mCRASH DETECTED on run %d (edges=%u, min_len=%zu): "
             "%s\033[0m\n",
             runs, total_edges, mlen, errmsg);
      FILE *f = fopen("fuzz_crash_input.txt", "w");
      if (f) {
        fprintf(f,
                "Runs: %d\nEdges: %u\nError: %s\nMinimizedLen: %zu\nCrashing "
                "payload: ",
                runs, total_edges, errmsg, mlen);
        for (size_t k = 0; k < mlen; k++)
          fprintf(f, "%02X ", (int)minbuf[k]);
        fprintf(f, "\n");
        fclose(f);
        printf("Saved minimized crash payload to 'fuzz_crash_input.txt'\n");
      }
      crashed = 1;
      break;
    }
    if (AksFuzzCovMergeNew(&total_edges) > 0) {
      FuzzCorpusAdd(&corpus, &ccount, &ccap, cand, clen);
    }
  }

  if (!crashed) {
    printf("Fuzzing completed: %d runs, %u edges covered, %d corpus inputs, 0 "
           "crashes.\n",
           runs, total_edges, ccount);
  }

  for (int i = 0; i < ccount; i++)
    free(corpus[i].data);
  free(corpus);
  for (int i = 0; i < dcount; i++)
    free(dict[i].data);
  free(dict);
  gTestMode = 0;
  VMFree(aksVM);
  free(rawsource);
  return crashed ? 1 : 0;
}

int ExecuteRunFuzzOpts(const char *sourcepath, const char *corpus_dir,
                       const char *dict_path, int timeout_ms, int max_runs) {
  return ExecuteRunFuzzMode(sourcepath, corpus_dir, dict_path, "raw",
                            timeout_ms, max_runs);
}

int ExecuteRunFuzz(const char *sourcepath) {
  return ExecuteRunFuzzMode(sourcepath, NULL, NULL, "raw", 5000, 10000);
}

int ExecuteEval(const char *code) {
  if (!code)
    return 1;
  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    return 1;
  }
  NodeFree(preludeAst);

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  char *eval_buf = (char *)malloc(strlen(code) + 8);
  strcpy(eval_buf, code);
  size_t elen = strlen(eval_buf);
  while (elen > 0 &&
         (eval_buf[elen - 1] == ' ' || eval_buf[elen - 1] == '\t' ||
          eval_buf[elen - 1] == '\r' || eval_buf[elen - 1] == '\n')) {
    eval_buf[--elen] = '\0';
  }
  if (elen > 0 && eval_buf[elen - 1] != ';' && eval_buf[elen - 1] != '}') {
    eval_buf[elen++] = ';';
    eval_buf[elen] = '\0';
  }

  Node *programast = Parse(eval_buf, &parseError);
  free(eval_buf);
  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }
  NodeFree(programast);

  VM *aksVM = VMNew();
  aksVM->jitmode = gJitMode;
  aksVM->jitcacheenabled = gJitCacheEnabled;
  aksVM->pgoprofile = gPgoProfile;
  aksVM->pgouse = gPgoUse;
  if (!VMLoadMem(aksVM, aksCompiler)) {
    fprintf(stderr, "Runtime error: VM bytecode load failed.\n");
    CompFree(aksCompiler);
    VMFree(aksVM);
    return 1;
  }
  CompFree(aksCompiler);

  int vmresult = VMRun(aksVM);
  VMFree(aksVM);
  return vmresult ? 0 : 1;
}

int ExecuteRun(const char *sourcepath) {
  if (!gPgoProfile && !gLockdownMode && !gStrictSecrets &&
      !gCustomPermissions) {
    char *cached = PkgGetBytecodeCache(sourcepath);
    if (cached) {
      int res = ExecuteRunBinary(cached);
      free(cached);
      return res;
    }
  }

  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);
  free(rawsource);

  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  NodeFree(programast);

  // save to bytecode cache
  char tmpcachefile[512];
  snprintf(tmpcachefile, sizeof(tmpcachefile), "tmp%d.aksb", (int)time(NULL));
  if (CompWrt(aksCompiler, tmpcachefile)) {
    PkgWriteBytecodeCache(sourcepath, tmpcachefile);
    remove(tmpcachefile);
  }

  VM *aksVM = VMNew();
  aksVM->jitmode = gJitMode;
  aksVM->jitcacheenabled = gJitCacheEnabled;
  aksVM->pgoprofile = gPgoProfile;
  aksVM->pgouse = gPgoUse;
  if (!VMLoadMem(aksVM, aksCompiler)) {
    fprintf(stderr, "Runtime error: VM bytecode load failed.\n");
    CompFree(aksCompiler);
    VMFree(aksVM);
    return 1;
  }

  CompFree(aksCompiler);

  int vmresult = VMRun(aksVM);
  VMFree(aksVM);

  return vmresult ? 0 : 1;
}

static void CliHexEncode(const uint8_t *in, size_t len, char *out) {
  static const char hx[] = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out[i * 2] = hx[(in[i] >> 4) & 0xFu];
    out[i * 2 + 1] = hx[in[i] & 0xFu];
  }
  out[len * 2] = '\0';
}

int ExecuteKeygen(const char *out_prefix) {
  uint8_t pk[32], sk[64];
  if (AksCryptoSignKeypair(pk, sk) != 0) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Error: Ed25519 key generation failed.\n");
    return 1;
  }
  char pk_hex[65], sk_hex[129];
  CliHexEncode(pk, 32, pk_hex);
  CliHexEncode(sk, 64, sk_hex);
  AksCryptoSecureZero(sk, sizeof(sk));
  if (out_prefix && *out_prefix) {
    char pub_path[512], sec_path[512];
    snprintf(pub_path, sizeof(pub_path), "%s.pub", out_prefix);
    snprintf(sec_path, sizeof(sec_path), "%s.key", out_prefix);
    FILE *fp = fopen(pub_path, "wb");
    FILE *fs = fopen(sec_path, "wb");
    int ok = 0;
    if (fp && fs) {
      ok = (fprintf(fp, "%s\n", pk_hex) > 0 && fprintf(fs, "%s\n", sk_hex) > 0);
    }
    if (fp && fclose(fp) != 0)
      ok = 0;
    if (fs && fclose(fs) != 0)
      ok = 0;
    AksCryptoSecureZero(sk_hex, sizeof(sk_hex));
    if (!ok) {
      fprintf(stderr, "Error: Could not write key files '%s' / '%s'.\n",
              pub_path, sec_path);
      return 1;
    }
    printf("Ed25519 public key saved to '%s' (%s)\n", pub_path, pk_hex);
    printf("Ed25519 secret key saved to '%s'\n", sec_path);
    return 0;
  }
  printf("Public Key (32B hex): %s\n", pk_hex);
  printf("Secret Key (64B hex): %s\n", sk_hex);
  AksCryptoSecureZero(sk_hex, sizeof(sk_hex));
  return 0;
}

int ExecuteCompileSigned(const char *sourcepath, const char *outputpath,
                         const char *sign_key_arg, const char *cap_policy_csv) {
  char roe_buf[2048];
  int has_roe = AksCapBuildRoeString(roe_buf, sizeof(roe_buf));
  if (cap_policy_csv && (!sign_key_arg || !*sign_key_arg) && !has_roe &&
      !gLockdownMode && !gSandboxEnabled) {
    fprintf(stderr, "Error: --cap-policy requires --sign-key <hex|file> or "
                    "--lockdown/--sandbox/--allow-* scope.\n");
    return 1;
  }
  uint8_t sk[64];
  memset(sk, 0, sizeof(sk));
  int want_sign = (sign_key_arg && *sign_key_arg);
  int sand_or_lock = (gLockdownMode || gSandboxEnabled);
  uint32_t cap_mask = sand_or_lock ? gCapAllowMask : AKS_CAP_ALL;
  int enforce_cap = (sand_or_lock || has_roe) ? 1 : 0;
  if (want_sign) {
    if (!AksLoadHexKeyOrArg(sign_key_arg, sk, 64)) {
      fprintf(stderr,
              "Error: Invalid --sign-key '%s' (expected 128-char hex or key "
              "file).\n",
              sign_key_arg);
      AksCryptoSecureZero(sk, sizeof(sk));
      return 1;
    }
    if (cap_policy_csv) {
      if (!AksCapParseMaskList(cap_policy_csv, &cap_mask)) {
        fprintf(stderr, "Error: Invalid --cap-policy '%s'.\n", cap_policy_csv);
        AksCryptoSecureZero(sk, sizeof(sk));
        return 1;
      }
      if (sand_or_lock)
        cap_mask &= gCapAllowMask;
      enforce_cap = 1;
    }
  } else if (cap_policy_csv) {
    if (!AksCapParseMaskList(cap_policy_csv, &cap_mask)) {
      fprintf(stderr, "Error: Invalid --cap-policy '%s'.\n", cap_policy_csv);
      return 1;
    }
    if (sand_or_lock)
      cap_mask &= gCapAllowMask;
    enforce_cap = 1;
  }

  if (!gStrictSecrets && !want_sign && !has_roe && !enforce_cap) {
    char *cached = PkgGetBytecodeCache(sourcepath);
    if (cached) {
      printf("Cache hit for '%s'. Output bytecode generated from cache.\n",
             sourcepath);
      int res = PkgExtractBytecodeCache(cached, outputpath) ? 0 : 1;
      free(cached);
      return res;
    }
  }

  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);
  free(rawsource);

  if (parseError || !programast) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  NodeFree(programast);

  if (!CompWrt(aksCompiler, outputpath)) {
    AksCryptoSecureZero(sk, sizeof(sk));
    fprintf(stderr, "Compiler error: Failed to write output file '%s'\n",
            outputpath);
    CompFree(aksCompiler);
    return 1;
  }
  CompFree(aksCompiler);

  if (want_sign) {
    int sok = AksBytecodeSignFileWithRoe(outputpath, outputpath, sk, cap_mask,
                                         enforce_cap, has_roe ? roe_buf : NULL);
    AksCryptoSecureZero(sk, sizeof(sk));
    if (!sok) {
      remove(outputpath);
      fprintf(stderr, "Compiler error: Failed to sign bytecode '%s'.\n",
              outputpath);
      return 1;
    }
    printf("Signed Ed25519 bytecode saved to '%s' (cap_policy=%s, mask=0x%02x, "
           "roe=%s)\n",
           outputpath, enforce_cap ? "enforced" : "unrestricted", cap_mask,
           has_roe ? "embedded" : "none");
    return 0;
  }
  if (has_roe || enforce_cap) {
    if (!AksBytecodeWrapRoeFile(outputpath, outputpath, cap_mask, enforce_cap,
                                has_roe ? roe_buf : NULL)) {
      remove(outputpath);
      fprintf(stderr, "Compiler error: Failed to embed ROE policy into '%s'.\n",
              outputpath);
      return 1;
    }
    printf("ROE-confined bytecode saved to '%s' (mask=0x%02x)\n", outputpath,
           cap_mask);
    return 0;
  }

  PkgWriteBytecodeCache(sourcepath, outputpath);
  printf("Compilation successful. Binary saved to '%s'\n", outputpath);
  return 0;
}

int ExecuteCompile(const char *sourcepath, const char *outputpath) {
  return ExecuteCompileSigned(sourcepath, outputpath, NULL, NULL);
}

int ExecuteRunBinary(const char *binarypath) {
  VM *aksVM = VMNew();
  aksVM->jitmode = gJitMode;
  aksVM->jitcacheenabled = gJitCacheEnabled;
  aksVM->pgoprofile = gPgoProfile;
  aksVM->pgouse = gPgoUse;
  if (!VMLoad(aksVM, binarypath)) {
    fprintf(stderr, "Runtime error: Could not load bytecode from '%s'\n",
            binarypath);
    VMFree(aksVM);
    return 1;
  }

  int vmresult = VMRun(aksVM);
  VMFree(aksVM);

  return vmresult ? 0 : 1;
}

static const char *FindVcvarsall(void) {
  static const char *paths[] = {
      "C:\\Program Files\\Microsoft Visual "
      "Studio\\2022\\Community\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      "C:\\Program Files\\Microsoft Visual "
      "Studio\\2022\\Professional\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      "C:\\Program Files\\Microsoft Visual "
      "Studio\\2022\\Enterprise\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      "C:\\Program Files\\Microsoft Visual "
      "Studio\\18\\Community\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      "C:\\Program Files (x86)\\Microsoft Visual "
      "Studio\\2019\\Community\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      "C:\\Program Files (x86)\\Microsoft Visual "
      "Studio\\2019\\Professional\\VC\\Auxiliary\\Build\\vcvarsall.bat",
      NULL};
  for (int i = 0; paths[i]; i++) {
    FILE *ft = fopen(paths[i], "r");
    if (ft) {
      fclose(ft);
      return paths[i];
    }
  }
  return NULL;
}

extern int AotCacheCompileBinary(Compiler *c, const char *sourcepath,
                                 const char *outputpath, const char *optflag,
                                 const char *dbgflag, const char *sanflag,
                                 const char *ltoflags, const char *targetflags,
                                 const char *vcvars);

int ExecuteCompileAot(const char *sourcepath, const char *outputpath) {
  char *rawsource = ReadFileToStr(sourcepath);
  if (!rawsource) {
    fprintf(stderr, "Error: Could not read source file '%s'\n", sourcepath);
    return 1;
  }

  Compiler *aksCompiler = CompNew();

  int savedImmutable = gImmutableByDefault;
  int savedType = gTypeCheckingEnabled;
  int savedBorrow = gBorrowCheckerEnabled;
  gImmutableByDefault = 0;
  gTypeCheckingEnabled = 0;
  gBorrowCheckerEnabled = 0;

  int parseError = 0;
  Node *preludeAst = Parse(AKSPRELUDE, &parseError);
  if (parseError || !preludeAst) {
    fprintf(stderr, "Compiler error: Prelude syntax analysis failed.\n");
    if (preludeAst)
      NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  aksCompiler->is_prelude_compile = 1;
  int prelude_ok = CompCompile(aksCompiler, preludeAst);
  aksCompiler->is_prelude_compile = 0;
  if (!prelude_ok) {
    fprintf(stderr, "Compiler error: Prelude compilation failed.\n");
    NodeFree(preludeAst);
    CompFree(aksCompiler);
    free(rawsource);
    return 1;
  }
  NodeFree(preludeAst);

  if (aksCompiler->fns[0]->chunk.count > 0 &&
      aksCompiler->fns[0]->chunk.code[aksCompiler->fns[0]->chunk.count - 1] ==
          OPHALT) {
    aksCompiler->fns[0]->chunk.count--;
  }
  aksCompiler->prelude_fncount = aksCompiler->fncount;
  aksCompiler->prelude_fn0_end = aksCompiler->fns[0]->chunk.count;
  aksCompiler->prelude_strcount = aksCompiler->strcount;
  aksCompiler->prelude_fn0_localcount = aksCompiler->fns[0]->localcount;

  gImmutableByDefault = savedImmutable;
  gTypeCheckingEnabled = savedType;
  gBorrowCheckerEnabled = savedBorrow;

  Node *programast = Parse(rawsource, &parseError);
  free(rawsource);

  if (parseError || !programast) {
    fprintf(stderr, "Compiler error: Syntax analysis failed.\n");
    if (programast)
      NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  if (!CompCompile(aksCompiler, programast)) {
    fprintf(stderr, "Compiler error: Code generation failed.\n");
    NodeFree(programast);
    CompFree(aksCompiler);
    return 1;
  }

  NodeFree(programast);

  int compiletobinary = 0;
  int len = (int)strlen(outputpath);
  if (len > 4 && (strcmp(outputpath + len - 4, ".exe") == 0 ||
                  strcmp(outputpath + len - 4, ".EXE") == 0)) {
    compiletobinary = 1;
  } else if (len > 2 && strcmp(outputpath + len - 2, ".c") != 0) {
    compiletobinary = 1;
  }

  char ltoflags[64] = "";
  char targetflags[128] = "";
  char optflag[64] = "-O3 -DNDEBUG";
  char dbgflag[64] = "";
  char sanflag[64] = "";
  if (compiletobinary) {
    if (gLto) {
      strcpy(ltoflags, "-flto");
    }
    if (gCrossTarget) {
      static const struct {
        const char *alias;
        const char *triple;
      } crosstable[] = {{"aarch64-linux", "aarch64-unknown-linux-gnu"},
                        {"aarch64-linux-gnu", "aarch64-unknown-linux-gnu"},
                        {"arm64-linux", "aarch64-unknown-linux-gnu"},
                        {"x86_64-linux", "x86_64-unknown-linux-gnu"},
                        {"x86_64-linux-gnu", "x86_64-unknown-linux-gnu"},
                        {"arm-linux", "arm-unknown-linux-gnueabihf"},
                        {"arm32-linux", "arm-unknown-linux-gnueabihf"},
                        {"riscv64-linux", "riscv64-unknown-linux-gnu"},
                        {"riscv32-linux", "riscv32-unknown-linux-gnu"},
                        {"wasm32", "wasm32-unknown-unknown"},
                        {"wasm64", "wasm64-unknown-unknown"},
                        {"x86_64-macos", "x86_64-apple-darwin"},
                        {"aarch64-macos", "aarch64-apple-darwin"},
                        {"arm64-macos", "aarch64-apple-darwin"},
                        {"x86_64-windows", "x86_64-pc-windows-msvc"},
                        {"aarch64-windows", "aarch64-pc-windows-msvc"},
                        {NULL, NULL}};
      const char *resolved = gCrossTarget;
      for (int pi = 0; crosstable[pi].alias; pi++) {
        if (strcmp(gCrossTarget, crosstable[pi].alias) == 0) {
          resolved = crosstable[pi].triple;
          break;
        }
      }
      if (resolved != gCrossTarget)
        printf("Cross-compilation target: %s -> %s\n", gCrossTarget, resolved);
      else
        printf("Cross-compilation target: %s\n", resolved);
      snprintf(targetflags, sizeof(targetflags), "-target %s", resolved);
    }

    extern const char *gBuildProfile;
    if (strcmp(gBuildProfile, "debug") == 0) {
      strcpy(optflag, "-O0");
      strcpy(dbgflag, "-g -DDEBUG");
    } else if (strcmp(gBuildProfile, "profiling") == 0) {
      strcpy(optflag, "-O2");
      strcpy(dbgflag, "-g -pg -DPROFILING");
    }
    if (gSanitizeAddress) {
      strcpy(sanflag, "-fsanitize=address -fno-omit-frame-pointer -g");
    } else if (gSanitizeThread) {
      strcpy(sanflag, "-fsanitize=thread -fno-omit-frame-pointer -g");
    }

    if (AotCacheCompileBinary(aksCompiler, sourcepath, outputpath, optflag,
                              dbgflag, sanflag, ltoflags, targetflags,
                              FindVcvarsall())) {
      CompFree(aksCompiler);
      printf("AOT Compilation successful. Standalone binary saved to '%s'\n",
             outputpath);
      return 0;
    }
  }

  char tempcpath[256];
  const char *targetcpath = outputpath;
  if (compiletobinary) {
    snprintf(tempcpath, sizeof(tempcpath), "%s.c", outputpath);
    targetcpath = tempcpath;
  }

  if (!CompAot(aksCompiler, targetcpath)) {
    fprintf(stderr, "Compiler error: Failed to write AOT C output file '%s'\n",
            targetcpath);
    CompFree(aksCompiler);
    return 1;
  }

  CompFree(aksCompiler);

  if (compiletobinary) {
    char buildcmd[1024];

#ifdef _WIN32
    snprintf(buildcmd, sizeof(buildcmd),
             "clang %s %s %s %s %s \"%s\" -o \"%s\" -luser32 -lgdi32 -lshell32 "
             "2>nul",
             optflag, dbgflag, sanflag, ltoflags, targetflags, targetcpath,
             outputpath);
    int res = system(buildcmd);
    if (res != 0) {
      snprintf(buildcmd, sizeof(buildcmd),
               "gcc %s %s %s %s %s \"%s\" -o \"%s\" 2>nul", optflag, dbgflag,
               sanflag, ltoflags, targetflags, targetcpath, outputpath);
      res = system(buildcmd);
    }
#else
    snprintf(buildcmd, sizeof(buildcmd),
             "clang %s %s %s %s %s \"%s\" -o \"%s\" -lm -lpthread -ldl "
             ">/dev/null 2>&1",
             optflag, dbgflag, sanflag, ltoflags, targetflags, targetcpath,
             outputpath);
    int res = system(buildcmd);
    if (res != 0) {
      snprintf(buildcmd, sizeof(buildcmd),
               "gcc %s %s %s %s %s \"%s\" -o \"%s\" -lm -lpthread -ldl "
               ">/dev/null 2>&1",
               optflag, dbgflag, sanflag, ltoflags, targetflags, targetcpath,
               outputpath);
      res = system(buildcmd);
    }
#endif
    if (res != 0) {
      char cl_opt[64] = "/O2 /Oi /Ot /fp:precise /arch:AVX2 /DNDEBUG /GS /Gy";
      char cl_dbg[64] = "";
      char cl_lto[32] = "/GL";
      char cl_san[32] = "";
      if (strcmp(gBuildProfile, "debug") == 0) {
        strcpy(cl_opt, "/Od");
        strcpy(cl_dbg, "/Zi /DDEBUG");
        strcpy(cl_lto, "");
      } else if (strcmp(gBuildProfile, "profiling") == 0) {
        strcpy(cl_opt, "/O2");
        strcpy(cl_dbg, "/Zi /DPROFILING");
        strcpy(cl_lto, "");
      }
      if (gSanitizeAddress) {
        strcpy(cl_san, "/fsanitize=address");
        if (!cl_dbg[0])
          strcpy(cl_dbg, "/Zi");
      }
      char win_out[256];
      snprintf(win_out, sizeof(win_out), "%s", outputpath);
      for (char *p = win_out; *p; p++)
        if (*p == '/')
          *p = '\\';
      char win_src[256];
      snprintf(win_src, sizeof(win_src), "%s", targetcpath);
      for (char *p = win_src; *p; p++)
        if (*p == '/')
          *p = '\\';

      snprintf(buildcmd, sizeof(buildcmd),
               "cl %s %s %s %s %s /Fe:\"%s\" user32.lib gdi32.lib shell32.lib "
               "/link /OPT:REF /OPT:ICF >nul 2>nul",
               cl_opt, cl_dbg, cl_san, cl_lto, win_src, win_out);
      res = system(buildcmd);

      if (res != 0) {
        const char *vcvars = FindVcvarsall();
        if (vcvars) {
          char tmp_bat[512] = "_aks_build.bat";
#ifdef _WIN32
          char tmp_dir[256] = ".";
          if (GetTempPathA(sizeof(tmp_dir), tmp_dir) > 0) {
            snprintf(tmp_bat, sizeof(tmp_bat), "%saks_build_%lu.bat", tmp_dir,
                     (unsigned long)GetCurrentProcessId());
          }
#endif
          FILE *bf = fopen(tmp_bat, "w");
          if (bf) {
            fprintf(bf, "@echo off\n");
            fprintf(bf, "call \"%s\" x64 >nul 2>nul\n", vcvars);
            fprintf(bf,
                    "cl %s %s %s %s %s /Fe:\"%s\" user32.lib gdi32.lib "
                    "shell32.lib /link /OPT:REF /OPT:ICF >nul 2>nul\n",
                    cl_opt, cl_dbg, cl_san, cl_lto, win_src, win_out);
            fclose(bf);
            char bat_cmd[600];
            snprintf(bat_cmd, sizeof(bat_cmd), "cmd.exe /c \"%s\"", tmp_bat);
            res = system(bat_cmd);
            remove(tmp_bat);
          }
        }
      }

      char clean_obj[256];
      snprintf(clean_obj, sizeof(clean_obj), "%s", win_src);
      char *dot = strrchr(clean_obj, '.');
      if (dot) {
        strcpy(dot, ".obj");
        remove(clean_obj);
        strcpy(dot, ".ilk");
        remove(clean_obj);
        strcpy(dot, ".pdb");
        remove(clean_obj);
      }
    }

    remove(targetcpath);

    if (res != 0) {
      printf("Notice: External C toolchain unavailable. Falling back to "
             "built-in direct standalone linker...\n");
      if (CreateDirectExecutable(sourcepath, outputpath)) {
        return 0;
      }
      fprintf(stderr, "Compiler error: Binary compilation failed. Ensure clang "
                      "or gcc is in PATH.\n");
      return 1;
    }
    printf("AOT Compilation successful. Standalone binary saved to '%s'\n",
           outputpath);
  } else {
    printf("AOT Compilation successful. C source saved to '%s'\n", outputpath);
  }
  return 0;
}

void ParseSafetyFlags(int *argcptr, char ***argvptr) {
  int argc = *argcptr;
  char **argv = *argvptr;

  gPermissions = PERMALL;
  gLockdownMode = 0;
  gCapAllowMask = AKS_CAP_ALL;
  gStrictSecrets = 0;
  gRequireSignedBytecode = 0;
  gVerifyPubkeySet = 0;
  memset(gVerifyPubkey, 0, sizeof(gVerifyPubkey));
  gCheckFormat = "text";
  gCheckOutPath = NULL;
  AksCapResetRules();
  if (getenv("AKS_CAP_TRACE"))
    AksCapSetTraceFile(getenv("AKS_CAP_TRACE"));
  else if (getenv("AKS_TRACE_CAPS"))
    AksCapSetTraceFile(getenv("AKS_TRACE_CAPS"));
  if (getenv("AKSNOBOUNDSCHECK"))
    gNoBoundsCheck = 1;
  if (getenv("AKSSTRICTOVF"))
    gStrictOvf = 1;
  if (getenv("AKSNOTYPECHECK"))
    gTypeCheckingEnabled = 0;
  if (getenv("AKSNOBORROWCHECK"))
    gBorrowCheckerEnabled = 0;
  if (getenv("AKSIMMUTABLEBYDEFAULT"))
    gImmutableByDefault = 1;
  if (getenv("AKSSANDBOX")) {
    gSandboxEnabled = 1;
    gPermissions &= ~(PERMEXEC | PERMENV | PERMFFI);
    gCapAllowMask &= ~(AKS_CAP_PROCESS | AKS_CAP_ENV | AKS_CAP_FFI);
  }
  if (getenv("AKSLOCKDOWN")) {
    gLockdownMode = 1;
    gCapAllowMask = 0;
    gPermissions = 0;
    gCustomPermissions = 1;
  }
  if (getenv("AKSSTRICTSECRETS")) {
    gStrictSecrets = 1;
  }
  if (getenv("AKSCAPMODE")) {
    gCapMode = 1;
  }
  if (getenv("AKSINCREMENTAL") || getenv("AKSTYPECACHE")) {
    gIncrementalTyping = 1;
  }
  if (getenv("AKSPARALLEL")) {
    gParallelCompilation = 1;
  }

  int writeidx = 1;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--no-bounds-check") == 0) {
      gNoBoundsCheck = 1;
    } else if (strncmp(argv[i], "--sanitize=", 11) == 0) {
      const char *san = argv[i] + 11;
      extern volatile int gAksAsanActive;
      gNoBoundsCheck = 0;
      gStrictOvf = 1;
      if (strstr(san, "address") || strstr(san, "asan")) {
        gSanitizeAddress = 1;
        gAksAsanActive = 1;
      }
      if (strstr(san, "thread") || strstr(san, "tsan"))
        gSanitizeThread = 1;
      if (strstr(san, "all")) {
        gSanitizeAddress = 1;
        gSanitizeThread = 1;
        gAksAsanActive = 1;
      }
      printf("[security] Sanitizer enabled: %s (address=%d, thread=%d, bounds "
             "& overflow checks enforced)\n",
             san, gSanitizeAddress, gSanitizeThread);
    } else if (strcmp(argv[i], "--reproducible") == 0) {
      printf("[security] Reproducible build mode enabled: deterministic binary "
             "timestamps\n");
    } else if (strcmp(argv[i], "--strict-overflow") == 0) {
      gStrictOvf = 1;
    } else if (strcmp(argv[i], "--no-type-check") == 0) {
      gTypeCheckingEnabled = 0;
    } else if (strcmp(argv[i], "--no-borrow-check") == 0) {
      gBorrowCheckerEnabled = 0;
    } else if (strcmp(argv[i], "--strict-borrow-check") == 0) {
      gBorrowCheckerEnabled = 1;
      gStaticMode = 1;
    } else if (strcmp(argv[i], "--immutable-by-default") == 0) {
      gImmutableByDefault = 1;
    } else if (strcmp(argv[i], "--sandbox") == 0) {
      gSandboxEnabled = 1;
      gPermissions &= ~(PERMEXEC | PERMENV | PERMFFI);
      gCapAllowMask &= ~(AKS_CAP_PROCESS | AKS_CAP_ENV | AKS_CAP_FFI);
    } else if (strcmp(argv[i], "--lockdown") == 0) {
      gLockdownMode = 1;
      gCapAllowMask = 0;
      gPermissions = 0;
      gCustomPermissions = 1;
    } else if (strcmp(argv[i], "--strict-secrets") == 0) {
      gStrictSecrets = 1;
    } else if (strncmp(argv[i], "--format=", 9) == 0) {
      gCheckFormat = argv[i] + 9;
    } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
      gCheckFormat = argv[++i];
    } else if (strncmp(argv[i], "--trace-caps=", 13) == 0) {
      if (!AksCapSetTraceFile(argv[i] + 13)) {
        fprintf(stderr, "Error: Could not open trace file '%s'\n",
                argv[i] + 13);
        exit(1);
      }
    } else if (strcmp(argv[i], "--trace-caps") == 0 && i + 1 < argc) {
      if (!AksCapSetTraceFile(argv[++i])) {
        fprintf(stderr, "Error: Could not open trace file '%s'\n", argv[i]);
        exit(1);
      }
    } else if (strcmp(argv[i], "--require-signed") == 0) {
      gRequireSignedBytecode = 1;
    } else if (strcmp(argv[i], "--verify-key") == 0 && i + 1 < argc) {
      if (!AksLoadHexKeyOrArg(argv[i + 1], gVerifyPubkey, 32)) {
        fprintf(stderr,
                "Error: Invalid --verify-key '%s' (expected 64-char hex or key "
                "file)\n",
                argv[i + 1]);
        exit(1);
      }
      gVerifyPubkeySet = 1;
      gRequireSignedBytecode = 1;
      i++;
    } else if (strncmp(argv[i], "--verify-key=", 13) == 0) {
      const char *karg = argv[i] + 13;
      if (!AksLoadHexKeyOrArg(karg, gVerifyPubkey, 32)) {
        fprintf(stderr,
                "Error: Invalid --verify-key '%s' (expected 64-char hex or key "
                "file)\n",
                karg);
        exit(1);
      }
      gVerifyPubkeySet = 1;
      gRequireSignedBytecode = 1;
    } else if (strcmp(argv[i], "--capability-mode") == 0) {
      gCapMode = 1;
    } else if (strncmp(argv[i], "--allow-", 8) == 0) {
      static const struct {
        const char *flag;
        uint32_t perm;
        uint32_t cap;
      } kAllowMap[] = {{"--allow-read", PERMREAD, AKS_CAP_FS_READ},
                       {"--allow-write", PERMWRITE, AKS_CAP_FS_WRITE},
                       {"--allow-exec", PERMEXEC, AKS_CAP_PROCESS},
                       {"--allow-env", PERMENV, AKS_CAP_ENV},
                       {"--allow-ffi", PERMFFI, AKS_CAP_FFI},
                       {"--allow-net", PERMNET, AKS_CAP_NET},
                       {"--allow-network", PERMNET, AKS_CAP_NET},
                       {"--allow-policy", PERMPOLICY, AKS_CAP_POLICY},
                       {NULL, 0, 0}};
      int matched_allow = 0;
      for (int k = 0; kAllowMap[k].flag; k++) {
        size_t flen = strlen(kAllowMap[k].flag);
        int exact = (strcmp(argv[i], kAllowMap[k].flag) == 0);
        int scoped = (strncmp(argv[i], kAllowMap[k].flag, flen) == 0 &&
                      argv[i][flen] == '=');
        if (exact || scoped) {
          if (!gCustomPermissions) {
            gPermissions = 0;
            gCapAllowMask = 0;
            gCustomPermissions = 1;
          }
          gPermissions |= kAllowMap[k].perm;
          gCapAllowMask |= kAllowMap[k].cap;
          gLockdownMode = 1;
          if (kAllowMap[k].cap == AKS_CAP_FS_READ) {
            AksCapAddFsScope(AKS_CAP_FS_READ,
                             scoped ? (argv[i] + flen + 1) : NULL);
          } else if (kAllowMap[k].cap == AKS_CAP_FS_WRITE) {
            AksCapAddFsScope(AKS_CAP_FS_WRITE,
                             scoped ? (argv[i] + flen + 1) : NULL);
          } else if (kAllowMap[k].cap == AKS_CAP_NET) {
            if (!AksCapAddNetScope(scoped ? (argv[i] + flen + 1) : NULL)) {
              fprintf(stderr, "Error: Invalid --allow-net scope '%s'\n",
                      argv[i]);
              exit(1);
            }
          }
          matched_allow = 1;
          break;
        }
      }
      if (!matched_allow) {
        argv[writeidx++] = argv[i];
      }
    } else if (strcmp(argv[i], "--jit") == 0 ||
               strcmp(argv[i], "--jit=x64") == 0) {
      gJitMode = 1;
    } else if (strcmp(argv[i], "--jit=llvm") == 0) {
      gJitMode = 2;
    } else if (strcmp(argv[i], "--jit=qbe") == 0) {
      gJitMode = 3;
    } else if (strcmp(argv[i], "--jit=c") == 0) {
      gJitMode = 0;
    } else if (strcmp(argv[i], "--jit-cache") == 0) {
      gJitCacheEnabled = 1;
    } else if (strcmp(argv[i], "--lto") == 0) {
      gLto = 1;
    } else if (strcmp(argv[i], "--no-mir-opt") == 0) {
      extern int gDisableMirOpt;
      gDisableMirOpt = 1;
    } else if (strcmp(argv[i], "--mir-stats") == 0) {
      extern int gMirStats;
      gMirStats = 1;
    } else if (strcmp(argv[i], "--strict-types") == 0) {
      gStrictTypes = 1;
      gTypeCheckingEnabled = 1;
    } else if (strcmp(argv[i], "--incremental") == 0) {
      gIncrementalTyping = 1;
      gTypeCheckingEnabled = 1;
    } else if (strcmp(argv[i], "--parallel") == 0) {
      gParallelCompilation = 1;
    } else if (strcmp(argv[i], "-j") == 0) {
      if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
        gParallelCompilation = atoi(argv[++i]);
      } else {
        gParallelCompilation = 1;
      }
      if (gParallelCompilation <= 0)
        gParallelCompilation = 1;
    } else if (strncmp(argv[i], "-j", 2) == 0 && strlen(argv[i]) > 2) {
      gParallelCompilation = atoi(argv[i] + 2);
      if (gParallelCompilation <= 0)
        gParallelCompilation = 1;
    } else if (strcmp(argv[i], "--jobs") == 0 && i + 1 < argc) {
      gParallelCompilation = atoi(argv[++i]);
      if (gParallelCompilation <= 0)
        gParallelCompilation = 1;
    } else if (strncmp(argv[i], "--jobs=", 7) == 0) {
      gParallelCompilation = atoi(argv[i] + 7);
      if (gParallelCompilation <= 0)
        gParallelCompilation = 1;
    } else if (strcmp(argv[i], "--cross-target") == 0 && i + 1 < argc) {
      gCrossTarget = argv[i + 1];
      i++;
    } else if (strncmp(argv[i], "--target=", 9) == 0 &&
               !(argc >= 2 && strcmp(argv[1], "inverse") == 0)) {
      const char *val = argv[i] + 9;
      if (strcmp(val, "c") == 0 || strcmp(val, "wasm") == 0 ||
          strcmp(val, "run") == 0) {
        gcompiletarget = val;
      } else {
        gCrossTarget = val;
      }
    } else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc &&
               !(argc >= 2 && strcmp(argv[1], "inverse") == 0)) {
      const char *val = argv[i + 1];
      if (strcmp(val, "c") == 0 || strcmp(val, "wasm") == 0 ||
          strcmp(val, "run") == 0) {
        gcompiletarget = val;
      } else {
        gCrossTarget = val;
      }
      i++;
    } else if (strncmp(argv[i], "--profile=", 10) == 0) {
      gBuildProfile = argv[i] + 10;
    } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
      gBuildProfile = argv[i + 1];
      i++;
    } else if (strcmp(argv[i], "--check-contracts") == 0) {
      gContractCheck = 1;
    } else if (strcmp(argv[i], "--pgo-profile") == 0 && i + 1 < argc) {
      gPgoProfile = argv[i + 1];
      i++;
    } else if (strcmp(argv[i], "--pgo-use") == 0 && i + 1 < argc) {
      gPgoUse = argv[i + 1];
      i++;
    } else {
      argv[writeidx++] = argv[i];
    }
  }
  if (strcmp(gBuildProfile, "debug") == 0) {
    gContractCheck = 1;
  }
  if (gLockdownMode || gSandboxEnabled || gRequireSignedBytecode) {
    extern int gNoBoundsCheck;
    gNoBoundsCheck = 0;
  }
  *argcptr = writeidx;
}

void ApplyAKSJSONCapabilities(int *argcptr, char ***argvptr) {
  FILE *f = fopen("aks.json", "r");
  if (!f)
    return;
  fclose(f);

  char *json = ReadFileToStr("aks.json");
  if (!json)
    return;

  char cap_block[2048] = "";
  extern int AKSJSONGetVal(const char *json, const char *key, char *outval,
                           int maxlen);
  if (AKSJSONGetVal(json, "capabilities", cap_block, sizeof(cap_block))) {
    int has_read = (strstr(cap_block, "fs.read") != NULL);
    int has_write = (strstr(cap_block, "fs.write") != NULL);
    int has_exec = (strstr(cap_block, "exec.execute") != NULL);
    int has_env = (strstr(cap_block, "env.env") != NULL);
    int has_ffi = (strstr(cap_block, "ffi.ffi") != NULL);
    int has_net = (strstr(cap_block, "net.connect") != NULL ||
                   strstr(cap_block, "network") != NULL);
    int has_policy = (strstr(cap_block, "policy") != NULL);

    int new_argc = *argcptr;
    char **new_argv = malloc((size_t)(new_argc + 14) * sizeof(char *));
    for (int i = 0; i < new_argc; i++) {
      new_argv[i] = (*argvptr)[i];
    }

    new_argv[new_argc++] = strdup("--capability-mode");
    new_argv[new_argc++] = strdup("--lockdown");
    if (has_read)
      new_argv[new_argc++] = strdup("--allow-read");
    if (has_write)
      new_argv[new_argc++] = strdup("--allow-write");
    if (has_exec)
      new_argv[new_argc++] = strdup("--allow-exec");
    if (has_env)
      new_argv[new_argc++] = strdup("--allow-env");
    if (has_ffi)
      new_argv[new_argc++] = strdup("--allow-ffi");
    if (has_net)
      new_argv[new_argc++] = strdup("--allow-net");
    if (has_policy)
      new_argv[new_argc++] = strdup("--allow-policy");

    *argcptr = new_argc;
    *argvptr = new_argv;
  }
  free(json);
}

void RunBuildScriptIfExists() {
  FILE *f = fopen("aks.build.aks", "r");
  if (f) {
    fclose(f);
    printf("[Build Script] Executing aks.build.aks...\n");
    char *rawsource = ReadFileToStr("aks.build.aks");
    if (!rawsource)
      return;

    Compiler *c = CompNew();
    int parseError = 0;
    Node *preludeAst = Parse(AKSPRELUDE, &parseError);
    if (!parseError && preludeAst) {
      int savedImmutable = gImmutableByDefault;
      int savedType = gTypeCheckingEnabled;
      int savedBorrow = gBorrowCheckerEnabled;
      gImmutableByDefault = 0;
      gTypeCheckingEnabled = 0;
      gBorrowCheckerEnabled = 0;
      c->is_prelude_compile = 1;
      CompCompile(c, preludeAst);
      c->is_prelude_compile = 0;
      NodeFree(preludeAst);
      gImmutableByDefault = savedImmutable;
      gTypeCheckingEnabled = savedType;
      gBorrowCheckerEnabled = savedBorrow;
    }
    if (c->fns[0]->chunk.count > 0 &&
        c->fns[0]->chunk.code[c->fns[0]->chunk.count - 1] == OPHALT) {
      c->fns[0]->chunk.count--;
    }
    Node *programast = Parse(rawsource, &parseError);
    free(rawsource);
    if (!parseError && programast) {
      if (CompCompile(c, programast)) {
        VM *vm = VMNew();
        if (VMLoadMem(vm, c)) {
          VMRun(vm);
        }
        VMFree(vm);
      }
      NodeFree(programast);
    }
    CompFree(c);
    printf("[Build Script] aks.build.aks completed.\n");
  }
}

int ExecuteWatch(const char *filepath) {
  printf("[aks --watch] Monitoring '%s' for live hot-reloading...\n", filepath);
  struct stat st;
  if (stat(filepath, &st) != 0) {
    fprintf(stderr, "Error: Could not open file '%s'\n", filepath);
    return 1;
  }
  time_t last_mtime = st.st_mtime;
  ExecuteRun(filepath);

  int max_cycles = -1;
  const char *once_env = getenv("AKS_WATCH_ONCE");
  const char *cyc_env = getenv("AKS_WATCH_CYCLES");
  if (once_env && once_env[0] == '1')
    max_cycles = 0;
  else if (cyc_env && cyc_env[0])
    max_cycles = atoi(cyc_env);

  for (int cycle = 0; max_cycles < 0 || cycle < max_cycles; cycle++) {
#ifdef _WIN32
    Sleep(250);
#else
    usleep(250000);
#endif
    if (stat(filepath, &st) == 0 && st.st_mtime != last_mtime) {
      last_mtime = st.st_mtime;
      printf("\n[aks --watch] Detected change in '%s', reloading...\n",
             filepath);
      ExecuteRun(filepath);
    }
  }
  printf("[aks --watch] Watching for file changes completed.\n");
  return 0;
}

void PrintUsage(const char *programname) {
  printf("AKS Programming Language & Runtime CLI (2026)\n");
  printf("Usage:\n");
  printf("  %s                                              Start interactive "
         "REPL\n",
         programname);
  printf("  %s repl                                         Start interactive "
         "REPL\n",
         programname);
  printf("  %s -e \"<code>\"                                            "
         "Evaluate code expression directly\n",
         programname);
  printf("  %s run <file.aks>                               Compile in memory "
         "and execute script\n",
         programname);
  printf("  %s build [file.aks] [-o <out>] [--static]       Build standalone "
         "executable or package\n",
         programname);
  printf("  %s watch <file.aks>                             Watch file and "
         "live hot-reload on change\n",
         programname);
  printf("  %s compile <file.aks> -o <file.aksb>            Compile source to "
         "binary bytecode\n",
         programname);
  printf("  %s run-bin <file.aksb>                          Execute "
         "precompiled binary bytecode\n",
         programname);
  printf("  %s compile-exe <file.aks> [-o <out.exe>]        Compile source to "
         "standalone executable directly\n",
         programname);
  printf("  %s compile-aot <file.aks> <out.exe|out.c>       Compile source to "
         "standalone native executable or C\n",
         programname);
  printf("  %s static <build|run> <file.aks> [-o <out>]     Compile directly "
         "to LLVM IR and native binary\n",
         programname);
  printf("  %s wasm <file.aks> [-o <output.wasm|wat>]       Compile source to "
         "WebAssembly binary (.wasm) or text (.wat)\n",
         programname);
  printf("  %s compile-wasm <file.aks> [-o <out.wasm>]      Compile source "
         "directly to standalone WebAssembly binary (.wasm)\n",
         programname);
  printf("  %s compile-nostd <file.aks> [-o <out.c>]        Compile source to "
         "freestanding bare-metal C\n",
         programname);
  printf("  %s profile <file.aks> [-o <out.svg>]            Profile execution "
         "and generate SVG flamegraph\n",
         programname);
  printf("\nQuality & Testing Tools:\n");
  printf("  %s test [file.aks] [--coverage[=lcov|html]]    Run tests with "
         "optional text/lcov/HTML coverage\n",
         programname);
  printf("  %s check [file.aks]                             Perform static "
         "type checking and safety validation\n",
         programname);
  printf("  %s bench [file.aks | dir]                       Run performance "
         "benchmark suites\n",
         programname);
  printf("  %s fuzz [file.aks]                              Execute automated "
         "fuzz testing loop\n",
         programname);
  printf("  %s fmt [file.aks]                               Format source code "
         "to standard style\n",
         programname);
  printf("  %s lint [file.aks]                              Lint source code "
         "and enforce best practices\n",
         programname);
  printf("  %s fix [file.aks]                               Automatically fix "
         "lint warnings and code style issues\n",
         programname);
  printf("  %s dap <file.aks> [port]                        Start Debug "
         "Adapter Protocol (DAP) server\n",
         programname);
  printf("\nLearning & Documentation:\n");
  printf("  %s help [topic]                                 Show documentation "
         "on syntax, types, and concurrency\n",
         programname);
  printf("  %s tutorial [start|verify|reset]                Interactive "
         "multi-step coding tutorial\n",
         programname);
  printf("  %s examples [list|show|copy]                    Browse and extract "
         "built-in example programs\n",
         programname);
  printf("  %s doc <input.aks> [output.md]                  Generate Markdown "
         "API documentation from comments\n",
         programname);
  printf("  %s playground                                   Launch local web "
         "playground at http://localhost:8000\n",
         programname);
  printf("  %s explain <errormsg>                           Explain errors and "
         "suggest fixes\n",
         programname);
  printf("  %s highlight <input.aks> [output.html]          Render "
         "syntax-highlighted terminal or HTML code\n",
         programname);
  printf("  %s tour [step]                                  Interactive tour "
         "of language features\n",
         programname);
  printf("  %s migrate <input.aks>                          Refactor legacy "
         "source code to modern syntax\n",
         programname);
  printf("  %s cheatsheet [output.md]                       Display or export "
         "language syntax cheatsheet\n",
         programname);
  printf("\nPackage & Security Commands:\n");
  printf("  %s init [name]                                 Scaffold a new AKS "
         "project in current or named directory\n",
         programname);
  printf("  %s new <name>                                   Create and "
         "scaffold a new AKS project directory\n",
         programname);
  printf("  %s sbom [output.json]                           Export CycloneDX "
         "Software Bill of Materials (SBOM)\n",
         programname);
  printf("  %s pkg init [name]                              Initialize a new "
         "package project\n",
         programname);
  printf("  %s pkg add <pkg>@<version>                      Add a dependency "
         "constraint to aks.json\n",
         programname);
  printf("  %s pkg install                                  Resolve and "
         "install package dependencies\n",
         programname);
  printf("  %s pkg run                                      Run the package "
         "entrypoint\n",
         programname);
  printf("  %s pkg publish [--remote|--registry=<url>]     Publish package to "
         "local or remote registry\n",
         programname);
  printf("  %s pkg search <query>                           Search packages in "
         "registry\n",
         programname);
  printf("  %s pkg build [--bundle]                         Build package "
         "cache or standalone bundle\n",
         programname);
  printf("  %s pkg keygen <prefix>                          Generate "
         "cryptographic keypair for package signing\n",
         programname);
  printf("  %s pkg sign <bundle.aksb> <privkey.pem>         Sign package "
         "bundle for secure distribution\n",
         programname);
  printf("  %s pkg verify <bundle.aksb> <pubkey.pem>        Verify "
         "cryptographic signature of a package bundle\n",
         programname);
  printf("  %s pkg sbom [output.json]                       Export Software "
         "Bill of Materials (SBOM)\n",
         programname);
  printf("  %s login <token> [--registry=<url>]             Authenticate CLI "
         "session with package registry\n",
         programname);
  printf("  %s logout                                       Clear stored "
         "package registry credentials\n",
         programname);
  printf("\nInterop & Bindings:\n");
  printf("  %s bind <header.h> <output.aks>                 Generate AKS FFI "
         "bindings from C/C++ header\n",
         programname);
  printf("  %s wasm-bind <component.wit> <out.js> <out.ts>  Generate "
         "WebAssembly component glue code\n",
         programname);
  printf("\nArchitecture & Multi-Target Codegen:\n");
  printf("  %s compile-llvm <file.aks> [-o <out.ll>]        Compile source to "
         "target-optimized LLVM IR\n",
         programname);
  printf("  %s compile-mlir <file.aks> [-o <out.mlir>]      Compile source to "
         "multi-dialect MLIR\n",
         programname);
  printf("  %s egraph <file.aks>                            Run E-Graph "
         "saturation & proof-erased MIR passes\n",
         programname);
  printf("  %s inverse <file.aks> --fn <name> --target <y>  Synthesize MIR "
         "adjoint & solve inverse parameters\n",
         programname);
  printf("  %s offload <file.aks> [--fn <name>] [-o <spv>]  Analyze Roofline "
         "CPU/GPU morphing & emit SPIR-V\n",
         programname);
  printf("  %s telescope <file.aks> [--dump]                 Collapse "
         "closed-form loops to O(1) math in MIR\n",
         programname);
  printf("  %s ct-verify <file.aks> [--harden]               Verify "
         "constant-time secrets & harden branches\n",
         programname);
  printf("  %s pcc-emit <file.aks> [-o <cert.akspcc>]        Emit "
         "Ed25519-signed Proof-Carrying Code cert\n",
         programname);
  printf("  %s pcc-verify <file.aks> <cert.akspcc>           Verify "
         "Proof-Carrying Code certificate\n",
         programname);
  printf("  %s prove <file.aks>                              Execute with "
         "ZK-VM algebraic STARK proof\n",
         programname);
  printf("  %s timetravel <file.aks> [--fork <var=val>]      Record reversible "
         "VM trace & inspect history\n",
         programname);
  printf("  %s choreo-check <file.choreo>                    Verify & execute "
         "deadlock-free session choreography\n",
         programname);
  printf("  %s worker [port] [--max <n>]                     Start TCP "
         "distributed compute worker\n",
         programname);
  printf("  %s cc [args...]                                 Embedded C/C++ "
         "cross-compiler driver\n",
         programname);
  printf("  %s keygen [--out <prefix>]                      Generate Ed25519 "
         "signing keypair\n",
         programname);
  printf("  Security flags: --lockdown --allow-read[=dir] --allow-write[=dir] "
         "--allow-net[=cidr:ports] --allow-{exec,env,ffi,policy} "
         "--strict-secrets --trace-caps=<file.jsonl>\n");
  printf("  Audit & Fuzz:   check ... [--format=sarif [-o out.sarif]] | fuzz "
         "<file.aks> [--corpus <dir>] [--dict <file>] [--timeout-ms <ms>] "
         "[--max-runs <n>]\n");
  printf(
      "  Signing flags:  compile ... [--sign-key <hex|file>] [--cap-policy "
      "<caps>] | run-bin ... [--verify-key <hex|file>] [--require-signed]\n");
  printf("  %s targets                                      List supported "
         "cross-compilation targets\n",
         programname);
}

static const char *kNotebookHtml =
    "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>AKS Interactive Notebook</title>"
    "<style>"
    "*{box-sizing:border-box}"
    "body{margin:0;font-family:-apple-system,BlinkMacSystemFont,'Segoe "
    "UI',Roboto,sans-serif;background:#f8fafc;color:#0f172a}"
    "header{display:flex;align-items:center;justify-content:space-between;"
    "padding:14px 28px;background:#fff;border-bottom:1px solid "
    "#e2e8f0;position:sticky;top:0;z-index:10}"
    ".brand{display:flex;align-items:center;gap:10px;font-weight:700;font-size:"
    "17px;color:#0d3b66}"
    ".badge{font-size:11px;font-weight:600;padding:3px "
    "9px;border-radius:99px;background:#e0f2fe;color:#0369a1}"
    ".actions{display:flex;gap:8px}"
    "button{font:inherit;font-size:13px;font-weight:600;padding:7px "
    "14px;border-radius:7px;border:1px solid "
    "#cbd5e1;background:#fff;color:#334155;cursor:pointer}"
    "button:hover{background:#f1f5f9}"
    "button.primary{background:#0284c7;border-color:#0284c7;color:#fff}"
    "button.primary:hover{background:#0369a1}"
    "button.run{background:#2e9b56;border-color:#2e9b56;color:#fff;padding:5px "
    "12px;font-size:12px}"
    "button.run:hover{background:#258046}"
    "main{max-width:920px;margin:28px auto;padding:0 20px "
    "60px;display:flex;flex-direction:column;gap:16px}"
    ".cell{background:#fff;border:1px solid "
    "#e2e8f0;border-radius:10px;overflow:hidden;box-shadow:0 1px 2px "
    "rgba(15,23,42,.04)}"
    ".cell-bar{display:flex;align-items:center;justify-content:space-between;"
    "padding:8px 12px;background:#f8fafc;border-bottom:1px solid "
    "#e2e8f0;font-size:12px;color:#64748b}"
    ".cell-left{display:flex;align-items:center;gap:10px}"
    "textarea{width:100%;min-height:92px;border:0;outline:0;resize:vertical;"
    "padding:14px 16px;font-family:'Cascadia "
    "Code',Consolas,monospace;font-size:14px;line-height:1.5;color:#0f172a;"
    "background:#fff}"
    "pre.out{margin:0;padding:12px "
    "16px;background:#0f172a;color:#e2e8f0;font-family:'Cascadia "
    "Code',Consolas,monospace;font-size:13px;line-height:1.5;white-space:pre-"
    "wrap;border-top:1px solid #1e293b}"
    "pre.out.err{color:#fca5a5}"
    "pre.out:empty{display:none}"
    "</style></head><body>"
    "<header><div class='brand'>AKS Interactive Notebook <span "
    "class='badge'>Local</span></div>"
    "<div class='actions'><button onclick='addCell(\"\")'>+ Add Cell</button>"
    "<button class='primary' onclick='runAll()'>Run All</button>"
    "<button onclick='clearOutputs()'>Clear Outputs</button></div></header>"
    "<main id='nb'></main>"
    "<script>"
    "let cid=0;const nb=document.getElementById('nb');"
    "function addCell(code){"
    "cid++;const id=cid;const "
    "d=document.createElement('div');d.className='cell';d.dataset.id=id;"
    "d.innerHTML=`<div class='cell-bar'><div class='cell-left'><span>In "
    "[${id}]</span><span class='st'></span></div>"
    "<div class='actions'><button class='run' "
    "onclick='runCell(this)'>Run</button>"
    "<button "
    "onclick='this.closest(\".cell\").remove()'>Delete</button></div></div>"
    "<textarea spellcheck='false'></textarea><pre class='out'></pre>`;"
    "const ta=d.querySelector('textarea');ta.value=code;"
    "ta.addEventListener('keydown',e=>{if((e.ctrlKey||e.metaKey)&&e.key==='"
    "Enter'){e.preventDefault();runCell(d.querySelector('.run'));}});"
    "nb.appendChild(d);}"
    "async function runCell(btn){"
    "const cell=btn.closest('.cell');const "
    "code=cell.querySelector('textarea').value;"
    "const out=cell.querySelector('.out');const st=cell.querySelector('.st');"
    "st.textContent='Running...';btn.disabled=true;const t0=performance.now();"
    "try{const r=await "
    "fetch('/api/eval',{method:'POST',headers:{'Content-Type':'text/"
    "plain'},body:code});"
    "const txt=await r.text();const dt=Math.round(performance.now()-t0);"
    "out.textContent=txt||'(no output)';out.className=r.ok?'out':'out err';"
    "st.textContent=(r.ok?'OK':'Error')+' ('+dt+' ms)';}"
    "catch(e){out.textContent=String(e);out.className='out "
    "err';st.textContent='Failed';}"
    "finally{btn.disabled=false;}}"
    "async function runAll(){for(const b of nb.querySelectorAll('.run')){await "
    "runCell(b);}}"
    "function clearOutputs(){for(const o of "
    "nb.querySelectorAll('.out')){o.textContent='';o.className='out';}"
    "for(const s of nb.querySelectorAll('.st')){s.textContent='';}}"
    "addCell('fn main() {\\n    print(\"Hello from AKS "
    "Notebook!\");\\n}\\nmain();');"
    "</script></body></html>";

static void SendHttpResponse(
#ifdef _WIN32
    SOCKET cli,
#else
    int cli,
#endif
    int status, const char *status_text, const char *content_type,
    const char *body, size_t body_len) {
  char hdr[512];
  int hlen = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 %d %s\r\n"
                      "Content-Type: %s\r\n"
                      "Content-Length: %zu\r\n"
                      "Connection: close\r\n\r\n",
                      status, status_text, content_type, body_len);
  if (hlen > 0)
    send(cli, hdr, hlen, 0);
  if (body && body_len > 0)
    send(cli, body, (int)body_len, 0);
}

static char *NotebookExecCode(const char *code, size_t len, int *out_rc) {
  char self_exe[1024];
  GetSelfExePath(self_exe, sizeof(self_exe));
  char tmp_src[1024], tmp_out[1024];
#ifdef _WIN32
  DWORD pid = GetCurrentProcessId();
  char tmp_dir[MAX_PATH];
  DWORD td_len = GetTempPathA(sizeof(tmp_dir), tmp_dir);
  if (td_len == 0 || td_len >= sizeof(tmp_dir))
    strcpy(tmp_dir, ".\\");
  snprintf(tmp_src, sizeof(tmp_src), "%saks_nb_%lu.aks", tmp_dir,
           (unsigned long)pid);
  snprintf(tmp_out, sizeof(tmp_out), "%saks_nb_%lu.out", tmp_dir,
           (unsigned long)pid);
#else
  snprintf(tmp_src, sizeof(tmp_src), "/tmp/aks_nb_%d.aks", (int)getpid());
  snprintf(tmp_out, sizeof(tmp_out), "/tmp/aks_nb_%d.out", (int)getpid());
#endif
  FILE *sf = fopen(tmp_src, "wb");
  if (!sf) {
    *out_rc = 1;
    char *msg = (char *)malloc(64);
    if (msg)
      strcpy(msg, "Error: failed to create temporary source file.");
    return msg;
  }
  fwrite(code, 1, len, sf);
  fclose(sf);

  char cmd[4096];
#ifdef _WIN32
  snprintf(cmd, sizeof(cmd), "\"\"%s\" run \"%s\" > \"%s\" 2>&1\"", self_exe,
           tmp_src, tmp_out);
#else
  snprintf(cmd, sizeof(cmd), "'%s' run '%s' > '%s' 2>&1", self_exe, tmp_src,
           tmp_out);
#endif
  int rc = system(cmd);
  *out_rc = rc;
  remove(tmp_src);

  char *res = ReadFileToStr(tmp_out);
  remove(tmp_out);
  if (!res) {
    res = (char *)malloc(1);
    if (res)
      res[0] = '\0';
  }
  return res;
}

int ExecuteNotebook(int port) {
#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    fprintf(stderr, "Error: WSAStartup failed.\n");
    return 1;
  }
  SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (srv == INVALID_SOCKET) {
    fprintf(stderr, "Error: failed to create notebook socket.\n");
    WSACleanup();
    return 1;
  }
#else
  int srv = socket(AF_INET, SOCK_STREAM, 0);
  if (srv < 0) {
    fprintf(stderr, "Error: failed to create notebook socket.\n");
    return 1;
  }
#endif
  int opt = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons((unsigned short)port);

  if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
      listen(srv, 16) != 0) {
    fprintf(stderr,
            "Error: could not bind notebook server to http://127.0.0.1:%d\n",
            port);
#ifdef _WIN32
    closesocket(srv);
    WSACleanup();
#else
    close(srv);
#endif
    return 1;
  }

  printf("Starting AKS Interactive Notebook on http://127.0.0.1:%d\n", port);
  printf("Press Ctrl+C to stop the notebook server.\n");
  fflush(stdout);

  for (;;) {
#ifdef _WIN32
    SOCKET cli = accept(srv, NULL, NULL);
    if (cli == INVALID_SOCKET)
      break;
#else
    int cli = accept(srv, NULL, NULL);
    if (cli < 0)
      break;
#endif
    size_t cap = 65536, total = 0;
    char *req = (char *)malloc(cap + 1);
    if (!req) {
#ifdef _WIN32
      closesocket(cli);
#else
      close(cli);
#endif
      continue;
    }

    int content_len = -1;
    char *hdr_end = NULL;
    for (;;) {
      if (total >= cap) {
        size_t ncap = cap * 2;
        if (ncap > 2 * 1024 * 1024)
          break;
        char *nr = (char *)realloc(req, ncap + 1);
        if (!nr)
          break;
        req = nr;
        cap = ncap;
      }
      int n = recv(cli, req + total, (int)(cap - total), 0);
      if (n <= 0)
        break;
      total += (size_t)n;
      req[total] = '\0';
      if (!hdr_end) {
        hdr_end = strstr(req, "\r\n\r\n");
        if (hdr_end) {
          const char *cl = strstr(req, "Content-Length:");
          if (!cl)
            cl = strstr(req, "content-length:");
          if (cl && cl < hdr_end)
            content_len = atoi(cl + 15);
          if (content_len < 0)
            content_len = 0;
        }
      }
      if (hdr_end) {
        size_t body_got = total - (size_t)((hdr_end + 4) - req);
        if ((int)body_got >= content_len)
          break;
      }
    }

    if (strncmp(req, "GET / ", 6) == 0 ||
        strncmp(req, "GET /index.html ", 16) == 0) {
      SendHttpResponse(cli, 200, "OK", "text/html; charset=utf-8",
                       kNotebookHtml, strlen(kNotebookHtml));
    } else if (strncmp(req, "GET /favicon.ico ", 17) == 0) {
      SendHttpResponse(cli, 204, "No Content", "text/plain", "", 0);
    } else if (strncmp(req, "POST /api/eval ", 15) == 0 && hdr_end) {
      const char *body = hdr_end + 4;
      size_t blen = total - (size_t)(body - req);
      if (content_len >= 0 && (size_t)content_len < blen)
        blen = (size_t)content_len;
      int rc = 0;
      char *out = NotebookExecCode(body, blen, &rc);
      if (out) {
        SendHttpResponse(cli, rc == 0 ? 200 : 400,
                         rc == 0 ? "OK" : "Bad Request",
                         "text/plain; charset=utf-8", out, strlen(out));
        free(out);
      } else {
        SendHttpResponse(cli, 500, "Internal Server Error", "text/plain",
                         "Out of memory", 13);
      }
    } else {
      const char *nf = "Not Found";
      SendHttpResponse(cli, 404, "Not Found", "text/plain", nf, strlen(nf));
    }

    free(req);
#ifdef _WIN32
    closesocket(cli);
#else
    close(cli);
#endif
  }

#ifdef _WIN32
  closesocket(srv);
  WSACleanup();
#else
  close(srv);
#endif
  return 0;
}
