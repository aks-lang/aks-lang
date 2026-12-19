// Copyright (c) 2026 Anoop Kumar Sharma. All rights reserved.
#ifndef CLI_COMMANDS_H
#define CLI_COMMANDS_H
#include "value.h"
#include "vm.h"

typedef int (*SuiteFilterFn)(const char *fname, const char *fullpath);
extern const char *gProgramName;
extern int gSandboxEnabled;
extern int gCapMode;
extern uint32_t gPermissions;
extern int gCustomPermissions;
extern int gLockdownMode;
extern uint32_t gCapAllowMask;
extern int gStrictSecrets;
extern int gRequireSignedBytecode;
extern uint8_t gVerifyPubkey[32];
extern int gVerifyPubkeySet;
extern const char *gCheckFormat;
extern const char *gCheckOutPath;
extern int gParallelCompilation;
extern int gContractCheck;
extern int gJitMode; // =c, 1=x64, 2=llvm, 3=qbe
extern int gJitCacheEnabled;
extern int gLto;
extern const char *gCrossTarget;
extern const char *gPgoProfile;
extern const char *gPgoUse;
extern const char *gBuildProfile;
extern const char *gCoverageFormat;
extern const char *gCoverageOutPath;

int ExecuteRunBinary(const char *binarypath);
AKSValue GenerateRandomValue(const char *typename);
int ShouldRunTestSuiteWrapper(const char *fname, const char *fullpath);
char *ReadFileToStr(const char *path);
void GetSelfExePath(char *exepath, size_t sz);
int ExecuteRunTest(const char *sourcepath, int coverage);
int ShouldRunBenchSuiteFile(const char *fname, const char *fullpath);
int IsDirectoryPath(const char *path);
int ExecuteRunBench(const char *sourcepath, const char *savepath, const char *comparepath);
int ExecuteEval(const char *code);
void ParseSafetyFlags(int *argcptr, char ***argvptr);
int ExecuteWatch(const char *filepath);
void ApplyAKSJSONCapabilities(int *argcptr, char ***argvptr);
int ExecuteRunTestsDir(const char *dirpath, int coverage);
int ExecuteCompileAot(const char *sourcepath, const char *outputpath);
int ExecuteRun(const char *sourcepath);
int ExecuteRunCheck(const char *sourcepath);
int ExecuteRunFuzz(const char *sourcepath);
int ExecuteRunFuzzOpts(const char *sourcepath, const char *corpus_dir,
                       const char *dict_path, int timeout_ms, int max_runs);
int ExecuteRunFuzzMode(const char *sourcepath, const char *corpus_dir,
                       const char *dict_path, const char *mode, int timeout_ms, int max_runs);
int ExecuteCompile(const char *sourcepath, const char *outputpath);
int ExecuteCompileSigned(const char *sourcepath, const char *outputpath,
                         const char *sign_key_arg, const char *cap_policy_csv);
int ExecuteKeygen(const char *out_prefix);
int ExecuteRunBenchDir(const char *dirpath, const char *savepath, const char *comparepath);
void RunBuildScriptIfExists();
void PrintUsage(const char *programname);
int ExecuteNotebook(int port);
#endif
