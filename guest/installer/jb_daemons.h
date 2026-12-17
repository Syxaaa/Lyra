// SPDX-License-Identifier: GPL-3.0-or-later
// Manages Procursus/rootless /var/jb startup scripts (/var/jb/etc/rc.d/*),
// /var/jb Mach-O ad-hoc verification, and LaunchDaemon supervision + launchctl
// subcommands (list/load/unload/kickstart/start/stop).
// Included by idroid-installd.m (iOS) and tests/guest/installtxn.m (macOS).
#ifndef IDROID_JB_DAEMONS_H
#define IDROID_JB_DAEMONS_H

#import <Foundation/Foundation.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#import "jb_sync.h"

static inline uint64_t jbMonotonicSeconds(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return (uint64_t)ts.tv_sec;
}

static inline BOOL jbIsMachOFile(NSString *path) {
  if (!path.length) return NO;
  int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return NO;
  uint32_t hdr[2] = {0, 0};
  ssize_t n = read(fd, hdr, sizeof hdr);
  close(fd);
  if (n < 4) return NO;
  uint32_t magic = hdr[0];
  if (magic == 0xfeedfacfU || magic == 0xcffaedfeU ||
      magic == 0xfeedfaceU || magic == 0xcefaedfeU) {
    return YES;
  }
  if ((magic == 0xcafebabeU || magic == 0xbebafecaU) && n == 8) {
    uint32_t nfat = magic == 0xbebafecaU ? OSSwapInt32(hdr[1]) : hdr[1];
    return nfat >= 1 && nfat <= 32;
  }
  return NO;
}

static inline void jbSignIfMachO(NSString *path, JBSignBinary signFn,
                                 NSMutableDictionary<NSString *, id> *cache) {
  if (!signFn || !path.length) return;
  struct stat st;
  if (lstat(path.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode)) return;
  if (jbIsMachOFile(path)) (void)signFn(path, cache);
}

static inline NSUInteger jbSignJailbreakTree(NSString *jbRoot, JBSignBinary signFn,
                                               NSMutableDictionary<NSString *, id> *cache) {
  if (!signFn || !jbRoot.length) return 0;
  static NSString *const kSubdirs[] = {
      @"bin",
      @"sbin",
      @"usr/bin",
      @"usr/sbin",
      @"usr/libexec",
      @"usr/lib",
      @"Library/Frameworks",
      @"Library/MobileSubstrate",
      @"Library/PreferenceBundles",
      @"Library/PreferenceLoader",
      @"Library/dpkg",
  };
  NSFileManager *fm = NSFileManager.defaultManager;
  NSUInteger signedCount = 0;
  NSArray<NSURLResourceKey> *keys = @[NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey];
  for (size_t i = 0; i < sizeof(kSubdirs) / sizeof(kSubdirs[0]); ++i) {
    NSString *dir = [jbRoot stringByAppendingPathComponent:kSubdirs[i]];
    struct stat dst;
    if (lstat(dir.fileSystemRepresentation, &dst) != 0 || !S_ISDIR(dst.st_mode)) continue;
    NSDirectoryEnumerator<NSURL *> *en =
        [fm enumeratorAtURL:[NSURL fileURLWithPath:dir isDirectory:YES]
            includingPropertiesForKeys:keys
                               options:0
                          errorHandler:nil];
    for (NSURL *url in en) {
      NSNumber *isSym = nil, *isReg = nil;
      if (![url getResourceValue:&isSym forKey:NSURLIsSymbolicLinkKey error:nil] || isSym.boolValue) {
        continue;
      }
      if (![url getResourceValue:&isReg forKey:NSURLIsRegularFileKey error:nil] || !isReg.boolValue) {
        continue;
      }
      NSString *p = url.path;
      struct stat st;
      if (lstat(p.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode)) continue;
      BOOL candidate = (st.st_mode & 0111) != 0 || [p hasSuffix:@".dylib"] ||
                       [p.stringByDeletingLastPathComponent hasSuffix:@".framework"] ||
                       [p.stringByDeletingLastPathComponent hasSuffix:@".bundle"];
      if (!candidate || !jbIsMachOFile(p)) continue;
      if (signFn(p, cache) == ADHOC_SIGN_SIGNED) ++signedCount;
    }
  }
  return signedCount;
}

static inline BOOL jbShouldRunRcScript(NSString *name) {
  if (!name.length || [name hasPrefix:@"."] || [name hasSuffix:@"~"]) return NO;
  if ([name isEqualToString:@"ellekit-loader"]) return NO;
  return YES;
}

static inline BOOL jbSafeModeActiveWithMarkers(BOOL tweaksOptInKnown, BOOL tweaksEnabled,
                                               NSArray<NSString *> *markerPaths) {
  if (tweaksOptInKnown && !tweaksEnabled) return YES;
  for (NSString *path in markerPaths) {
    struct stat st;
    if (lstat(path.fileSystemRepresentation, &st) == 0) return YES;
  }
  return NO;
}

static inline BOOL jbIsSafeModeActive(void) {
  int tw = 1;
  size_t sz = sizeof tw;
  BOOL known = sysctlbyname("kern.idroid.tweaks", &tw, &sz, NULL, 0) == 0 && sz == sizeof tw;
  return jbSafeModeActiveWithMarkers(known, tw != 0, @[
      @"/private/var/idroid/safe-mode.txt",
      @"/var/mobile/.eksafemode",
      @"/private/var/mobile/.eksafemode",
      @"/private/var/jb/var/mobile/.eksafemode",
      @"/private/var/jb/usr/lib/ellekit/.safemode",
  ]);
}

static inline int jbWaitForChildWithTimeout(pid_t pid, int timeoutSeconds) {
  uint64_t deadline = jbMonotonicSeconds() + (uint64_t)(timeoutSeconds > 0 ? timeoutSeconds : 15);
  int status = 0;
  for (;;) {
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) return status;
    if (r < 0 && errno != EINTR) return -1;
    if (jbMonotonicSeconds() >= deadline) {
      kill(pid, SIGTERM);
      usleep(200000);
      if (waitpid(pid, &status, WNOHANG) <= 0) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
      }
      return -1;
    }
    usleep(20000);
  }
}

static inline NSUInteger jbRunStartupScripts(NSString *rcDir, JBSignBinary signFn,
                                             NSMutableDictionary<NSString *, id> *cache,
                                             int timeoutSeconds) {
  if (!rcDir.length) return 0;
  NSArray<NSString *> *entries = [NSFileManager.defaultManager contentsOfDirectoryAtPath:rcDir error:nil];
  if (!entries.count) return 0;
  NSArray<NSString *> *sorted = [entries sortedArrayUsingSelector:@selector(compare:)];
  NSUInteger executed = 0;
  const char *envp[] = {
      "PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
      "HOME=/var/root",
      "TMPDIR=/var/jb/tmp",
      NULL,
  };
  for (NSString *name in sorted) {
    if (!jbShouldRunRcScript(name)) continue;
    NSString *full = [rcDir stringByAppendingPathComponent:name];
    struct stat st;
    if (stat(full.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode) ||
        (st.st_mode & 0111) == 0) {
      continue;
    }
    jbSignIfMachO(full, signFn, cache);
    const char *pathC = full.fileSystemRepresentation;
    char *argvDirect[] = {(char *)pathC, NULL};
    pid_t pid = -1;
    int rc = posix_spawn(&pid, pathC, NULL, NULL, argvDirect, (char *const *)envp);
    if (rc == ENOEXEC) {
      const char *sh = access("/var/jb/bin/sh", X_OK) == 0 ? "/var/jb/bin/sh" : "/bin/sh";
      char *argvSh[] = {(char *)sh, (char *)pathC, NULL};
      rc = posix_spawn(&pid, sh, NULL, NULL, argvSh, (char *const *)envp);
    }
    if (rc == 0 && pid > 0) {
      (void)jbWaitForChildWithTimeout(pid, timeoutSeconds > 0 ? timeoutSeconds : 15);
      ++executed;
    }
  }
  return executed;
}

static inline NSString *jbNormalizeDaemonTarget(NSString *raw) {
  if (!raw.length) return @"";
  NSString *s = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if ([s hasPrefix:@"system/"]) return [s substringFromIndex:7];
  if ([s hasPrefix:@"gui/"] || [s hasPrefix:@"user/"] || [s hasPrefix:@"pid/"]) {
    NSRange first = [s rangeOfString:@"/"];
    if (first.location != NSNotFound && first.location + 1 < s.length) {
      NSRange second = [s rangeOfString:@"/" options:0
                                  range:NSMakeRange(first.location + 1, s.length - first.location - 1)];
      if (second.location != NSNotFound && second.location + 1 < s.length) {
        return [s substringFromIndex:second.location + 1];
      }
    }
  }
  return s;
}

@interface JBLaunchDaemonSpec : NSObject
@property(nonatomic, copy) NSString *label;
@property(nonatomic, copy) NSString *plistPath;
@property(nonatomic, copy) NSString *executable;
@property(nonatomic, copy) NSArray<NSString *> *arguments;
@property(nonatomic, copy) NSString *workingDirectory;
@property(nonatomic, copy) NSString *userName;
@property(nonatomic, copy) NSString *groupName;
@property(nonatomic, copy) NSDictionary<NSString *, NSString *> *environment;
@property(nonatomic, copy) NSString *standardOutPath;
@property(nonatomic, copy) NSString *standardErrorPath;
@property(nonatomic) BOOL runAtLoad;
@property(nonatomic) BOOL keepAlive;
@property(nonatomic) BOOL keepAliveOnCrash;
@property(nonatomic) BOOL disabled;
@property(nonatomic) int throttleSeconds;
@end

@implementation JBLaunchDaemonSpec
@end

static inline JBLaunchDaemonSpec *jbParseLaunchDaemonPlist(NSString *path, NSError **errorOut) {
  if (!path.length) return nil;
  NSData *data = [NSData dataWithContentsOfFile:path options:0 error:errorOut];
  if (!data) return nil;
  id obj = [NSPropertyListSerialization propertyListWithData:data
                                                     options:NSPropertyListImmutable
                                                      format:NULL
                                                       error:errorOut];
  if (![obj isKindOfClass:NSDictionary.class]) return nil;
  NSDictionary *dict = (NSDictionary *)obj;

  NSString *label = [dict[@"Label"] isKindOfClass:NSString.class] ? dict[@"Label"] : nil;
  label = [label stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if (!label.length) return nil;

  NSMutableArray<NSString *> *args = [NSMutableArray array];
  id progArgsObj = dict[@"ProgramArguments"];
  if ([progArgsObj isKindOfClass:NSArray.class]) {
    for (id item in (NSArray *)progArgsObj) {
      if (![item isKindOfClass:NSString.class]) return nil;
      [args addObject:(NSString *)item];
    }
  }
  NSString *program = [dict[@"Program"] isKindOfClass:NSString.class] ? dict[@"Program"] : nil;
  NSString *execPath = program.length ? program : (args.count ? args[0] : nil);
  if (!execPath.length) return nil;
  if (!args.count) [args addObject:execPath];

  JBLaunchDaemonSpec *spec = [[JBLaunchDaemonSpec alloc] init];
  spec.label = label;
  spec.plistPath = path;
  spec.executable = execPath;
  spec.arguments = args;
  if ([dict[@"WorkingDirectory"] isKindOfClass:NSString.class] && [dict[@"WorkingDirectory"] length]) {
    spec.workingDirectory = dict[@"WorkingDirectory"];
  }
  if ([dict[@"UserName"] isKindOfClass:NSString.class] && [dict[@"UserName"] length]) {
    spec.userName = dict[@"UserName"];
  }
  if ([dict[@"GroupName"] isKindOfClass:NSString.class] && [dict[@"GroupName"] length]) {
    spec.groupName = dict[@"GroupName"];
  }
  if ([dict[@"StandardOutPath"] isKindOfClass:NSString.class] && [dict[@"StandardOutPath"] length]) {
    spec.standardOutPath = dict[@"StandardOutPath"];
  }
  if ([dict[@"StandardErrorPath"] isKindOfClass:NSString.class] && [dict[@"StandardErrorPath"] length]) {
    spec.standardErrorPath = dict[@"StandardErrorPath"];
  }
  id envObj = dict[@"EnvironmentVariables"];
  if ([envObj isKindOfClass:NSDictionary.class]) {
    NSMutableDictionary<NSString *, NSString *> *env = [NSMutableDictionary dictionary];
    [(NSDictionary *)envObj enumerateKeysAndObjectsUsingBlock:^(id k, id v, BOOL *stop) {
      (void)stop;
      if ([k isKindOfClass:NSString.class]) {
        if ([v isKindOfClass:NSString.class]) env[(NSString *)k] = (NSString *)v;
        else if ([v isKindOfClass:NSNumber.class]) env[(NSString *)k] = [(NSNumber *)v stringValue];
      }
    }];
    spec.environment = env;
  }
  spec.runAtLoad = [dict[@"RunAtLoad"] isKindOfClass:NSNumber.class] ? [dict[@"RunAtLoad"] boolValue] : NO;
  spec.disabled = [dict[@"Disabled"] isKindOfClass:NSNumber.class] ? [dict[@"Disabled"] boolValue] : NO;

  id kaObj = dict[@"KeepAlive"];
  if ([kaObj isKindOfClass:NSNumber.class]) {
    spec.keepAlive = [kaObj boolValue];
    spec.keepAliveOnCrash = spec.keepAlive;
  } else if ([kaObj isKindOfClass:NSDictionary.class]) {
    NSDictionary *ka = (NSDictionary *)kaObj;
    if ([ka[@"SuccessfulExit"] isKindOfClass:NSNumber.class]) {
      spec.keepAliveOnCrash = ![ka[@"SuccessfulExit"] boolValue];
    } else if ([ka[@"Crashed"] isKindOfClass:NSNumber.class]) {
      spec.keepAliveOnCrash = [ka[@"Crashed"] boolValue];
    }
  }
  int throttle = 3;
  if ([dict[@"ThrottleInterval"] isKindOfClass:NSNumber.class]) {
    throttle = [dict[@"ThrottleInterval"] intValue];
  }
  if (throttle < 1) throttle = 1;
  if (throttle > 3600) throttle = 3600;
  spec.throttleSeconds = throttle;
  return spec;
}

@interface JBLaunchDaemonManager : NSObject {
 @private
  NSString *_daemonsDir;
  JBSignBinary _signFn;
  NSMutableDictionary<NSString *, id> *_signCache;
  NSMutableDictionary<NSString *, JBLaunchDaemonSpec *> *_specs;
  NSMutableDictionary<NSString *, NSNumber *> *_pids;
  NSMutableDictionary<NSString *, NSNumber *> *_lastExit;
  NSMutableDictionary<NSString *, NSNumber *> *_lastLaunchAt;
  NSMutableSet<NSString *> *_unloaded;
  BOOL _watchdogStarted;
}
- (instancetype)initWithDaemonsDir:(NSString *)dir signBlock:(JBSignBinary)signFn;
- (void)loadBootDaemons:(BOOL)safeMode;
- (BOOL)loadPath:(NSString *)path persistEnable:(BOOL)enable error:(NSString **)errorOut;
- (BOOL)unloadTarget:(NSString *)targetOrPath error:(NSString **)errorOut;
- (BOOL)kickstartTarget:(NSString *)target killFirst:(BOOL)killFirst error:(NSString **)errorOut;
- (BOOL)startTarget:(NSString *)target error:(NSString **)errorOut;
- (BOOL)stopTarget:(NSString *)target error:(NSString **)errorOut;
- (NSString *)listOutputForTarget:(NSString *)targetOpt found:(BOOL *)foundOut;
- (NSUInteger)reapAndSupervise;
- (void)startWatchdog;
- (void)stopAll;
@end

@implementation JBLaunchDaemonManager

- (instancetype)initWithDaemonsDir:(NSString *)dir signBlock:(JBSignBinary)signFn {
  self = [super init];
  if (self) {
    _daemonsDir = [dir copy];
    _signFn = [signFn copy];
    _signCache = [NSMutableDictionary dictionary];
    _specs = [NSMutableDictionary dictionary];
    _pids = [NSMutableDictionary dictionary];
    _lastExit = [NSMutableDictionary dictionary];
    _lastLaunchAt = [NSMutableDictionary dictionary];
    _unloaded = [NSMutableSet set];
  }
  return self;
}

- (NSArray<NSString *> *)plistPathsUnderDir:(NSString *)dir {
  NSArray<NSString *> *items = [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil];
  if (!items.count) return @[];
  NSArray<NSString *> *sorted = [items sortedArrayUsingSelector:@selector(compare:)];
  NSMutableArray<NSString *> *out = [NSMutableArray array];
  for (NSString *name in sorted) {
    if (![name hasPrefix:@"."] && [name hasSuffix:@".plist"]) {
      [out addObject:[dir stringByAppendingPathComponent:name]];
    }
  }
  return out;
}

- (BOOL)launchSpecLocked:(JBLaunchDaemonSpec *)spec error:(NSString **)errorOut {
  NSNumber *cur = _pids[spec.label];
  if (cur && cur.intValue > 0) {
    int st = 0;
    if (waitpid((pid_t)cur.intValue, &st, WNOHANG) == 0) return YES;
    _lastExit[spec.label] = @(WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? (128 + WTERMSIG(st)) : 1));
    [_pids removeObjectForKey:spec.label];
  }

  jbSignIfMachO(spec.executable, _signFn, _signCache);

  const char *execC = spec.executable.fileSystemRepresentation;
  if (!execC || !execC[0] || access(execC, X_OK) != 0) {
    if (errorOut) *errorOut = [NSString stringWithFormat:@"executable unavailable: %@", spec.executable];
    return NO;
  }

  NSUInteger argc = spec.arguments.count;
  char **argvC = (char **)calloc(argc + 1, sizeof(char *));
  if (!argvC) return NO;
  for (NSUInteger i = 0; i < argc; ++i) {
    argvC[i] = strdup(spec.arguments[i].UTF8String);
  }
  argvC[argc] = NULL;

  NSMutableDictionary<NSString *, NSString *> *mergedEnv = [NSMutableDictionary dictionaryWithDictionary:@{
      @"PATH": @"/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:/usr/bin:/bin:/usr/sbin:/sbin",
      @"HOME": @"/var/root",
      @"TMPDIR": @"/var/jb/tmp",
  }];
  if (spec.environment.count) [mergedEnv addEntriesFromDictionary:spec.environment];

  NSUInteger envCount = mergedEnv.count;
  char **envpC = (char **)calloc(envCount + 1, sizeof(char *));
  __block NSUInteger ei = 0;
  [mergedEnv enumerateKeysAndObjectsUsingBlock:^(NSString *k, NSString *v, BOOL *stop) {
    (void)stop;
    NSString *kv = [NSString stringWithFormat:@"%@=%@", k, v];
    envpC[ei++] = strdup(kv.UTF8String);
  }];
  envpC[ei] = NULL;

  BOOL haveUid = NO, haveGid = NO;
  uid_t targetUid = 0;
  gid_t targetGid = 0;
  if (spec.userName.length) {
    struct passwd *pw = getpwnam(spec.userName.UTF8String);
    if (pw) {
      targetUid = pw->pw_uid;
      targetGid = pw->pw_gid;
      haveUid = YES;
      haveGid = YES;
    }
  }
  if (spec.groupName.length) {
    struct group *gr = getgrnam(spec.groupName.UTF8String);
    if (gr) {
      targetGid = gr->gr_gid;
      haveGid = YES;
    }
  }

  const char *outPathC = spec.standardOutPath.length ? strdup(spec.standardOutPath.fileSystemRepresentation) : NULL;
  const char *errPathC = spec.standardErrorPath.length ? strdup(spec.standardErrorPath.fileSystemRepresentation) : NULL;
  const char *cwdC = spec.workingDirectory.length ? strdup(spec.workingDirectory.fileSystemRepresentation) : NULL;

  pid_t child = -1;
  int spawnErr = 0;
  if (!haveUid && !haveGid && !cwdC) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, outPathC ? outPathC : "/dev/null",
                                     O_WRONLY | O_CREAT | O_APPEND, 0644);
    posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, errPathC ? errPathC : "/dev/null",
                                     O_WRONLY | O_CREAT | O_APPEND, 0644);
    spawnErr = posix_spawn(&child, execC, &fa, NULL, argvC, envpC);
    posix_spawn_file_actions_destroy(&fa);
  } else {
    char *execCopy = strdup(execC);
    child = fork();
    if (child == 0) {
      (void)setsid();
      if (cwdC) (void)chdir(cwdC);
      int inFd = open("/dev/null", O_RDONLY);
      if (inFd >= 0) {
        if (inFd != STDIN_FILENO) { dup2(inFd, STDIN_FILENO); close(inFd); }
      }
      int outFd = open(outPathC ? outPathC : "/dev/null", O_WRONLY | O_CREAT | O_APPEND, 0644);
      if (outFd >= 0) {
        if (outFd != STDOUT_FILENO) { dup2(outFd, STDOUT_FILENO); close(outFd); }
      }
      int errFd = open(errPathC ? errPathC : "/dev/null", O_WRONLY | O_CREAT | O_APPEND, 0644);
      if (errFd >= 0) {
        if (errFd != STDERR_FILENO) { dup2(errFd, STDERR_FILENO); close(errFd); }
      }
      if (haveGid) (void)setgid(targetGid);
      if (haveUid) (void)setuid(targetUid);
      execve(execCopy, argvC, envpC);
      _exit(127);
    }
    if (child < 0) spawnErr = errno;
    free(execCopy);
  }

  for (NSUInteger i = 0; i < argc; ++i) free(argvC[i]);
  free(argvC);
  for (NSUInteger i = 0; i < envCount; ++i) free(envpC[i]);
  free(envpC);
  free((void *)outPathC);
  free((void *)errPathC);
  free((void *)cwdC);

  if (spawnErr != 0 || child <= 0) {
    if (errorOut) *errorOut = [NSString stringWithFormat:@"spawn failed: %s", strerror(spawnErr)];
    return NO;
  }
  _pids[spec.label] = @(child);
  _lastLaunchAt[spec.label] = @(jbMonotonicSeconds());
  return YES;
}

- (void)stopPidLocked:(pid_t)pid {
  if (pid <= 0) return;
  int st = 0;
  if (waitpid(pid, &st, WNOHANG) == pid) return;
  kill(pid, SIGTERM);
  for (int i = 0; i < 20; ++i) {
    if (waitpid(pid, &st, WNOHANG) != 0) return;
    usleep(50000);
  }
  kill(pid, SIGKILL);
  while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
}

- (void)loadBootDaemons:(BOOL)safeMode {
  @synchronized(self) {
    for (NSString *path in [self plistPathsUnderDir:_daemonsDir]) {
      JBLaunchDaemonSpec *spec = jbParseLaunchDaemonPlist(path, nil);
      if (!spec) continue;
      _specs[spec.label] = spec;
      if (!safeMode && !spec.disabled && ![_unloaded containsObject:spec.label] &&
          (spec.runAtLoad || spec.keepAlive)) {
        (void)[self launchSpecLocked:spec error:nil];
      }
    }
  }
}

- (BOOL)loadPath:(NSString *)path persistEnable:(BOOL)enable error:(NSString **)errorOut {
  struct stat st;
  if (!path.length || stat(path.fileSystemRepresentation, &st) != 0) {
    if (errorOut) *errorOut = [NSString stringWithFormat:@"No such file or directory: %@", path];
    return NO;
  }
  NSArray<NSString *> *paths = S_ISDIR(st.st_mode) ? [self plistPathsUnderDir:path] : @[path];
  BOOL loadedAny = NO;
  @synchronized(self) {
    for (NSString *p in paths) {
      JBLaunchDaemonSpec *spec = jbParseLaunchDaemonPlist(p, nil);
      if (!spec) continue;
      if (enable) spec.disabled = NO;
      [_unloaded removeObject:spec.label];
      _specs[spec.label] = spec;
      loadedAny = YES;
      if (!spec.disabled && (spec.runAtLoad || spec.keepAlive || spec.keepAliveOnCrash)) {
        (void)[self launchSpecLocked:spec error:errorOut];
      }
    }
  }
  if (!loadedAny && errorOut && !*errorOut) {
    *errorOut = [NSString stringWithFormat:@"No valid LaunchDaemon plist in %@", path];
  }
  return loadedAny;
}

- (JBLaunchDaemonSpec *)findSpecForTargetLocked:(NSString *)targetOrPath {
  NSString *norm = jbNormalizeDaemonTarget(targetOrPath);
  if (_specs[norm]) return _specs[norm];
  for (JBLaunchDaemonSpec *s in _specs.allValues) {
    if ([s.plistPath isEqualToString:targetOrPath] ||
        [s.plistPath.stringByDeletingPathExtension.lastPathComponent isEqualToString:norm]) {
      return s;
    }
  }
  if (_daemonsDir.length && norm.length) {
    NSString *candidate = [_daemonsDir stringByAppendingPathComponent:[norm stringByAppendingString:@".plist"]];
    JBLaunchDaemonSpec *parsed = jbParseLaunchDaemonPlist(candidate, nil);
    if (parsed) {
      _specs[parsed.label] = parsed;
      return parsed;
    }
  }
  return nil;
}

- (BOOL)unloadTarget:(NSString *)targetOrPath error:(NSString **)errorOut {
  @synchronized(self) {
    struct stat st;
    if ([targetOrPath hasSuffix:@".plist"] && stat(targetOrPath.fileSystemRepresentation, &st) == 0) {
      JBLaunchDaemonSpec *parsed = jbParseLaunchDaemonPlist(targetOrPath, nil);
      if (parsed && !_specs[parsed.label]) _specs[parsed.label] = parsed;
    }
    JBLaunchDaemonSpec *spec = [self findSpecForTargetLocked:targetOrPath];
    if (!spec) {
      if (errorOut) *errorOut = [NSString stringWithFormat:@"Could not find service: %@", targetOrPath];
      return NO;
    }
    [_unloaded addObject:spec.label];
    NSNumber *pidNum = _pids[spec.label];
    if (pidNum) {
      [self stopPidLocked:(pid_t)pidNum.intValue];
      [_pids removeObjectForKey:spec.label];
      _lastExit[spec.label] = @0;
    }
    return YES;
  }
}

- (BOOL)kickstartTarget:(NSString *)target killFirst:(BOOL)killFirst error:(NSString **)errorOut {
  @synchronized(self) {
    JBLaunchDaemonSpec *spec = [self findSpecForTargetLocked:target];
    if (!spec) {
      if (errorOut) *errorOut = [NSString stringWithFormat:@"Could not find service: %@", target];
      return NO;
    }
    [_unloaded removeObject:spec.label];
    spec.disabled = NO;
    if (killFirst && _pids[spec.label]) {
      [self stopPidLocked:(pid_t)[_pids[spec.label] intValue]];
      [_pids removeObjectForKey:spec.label];
    }
    return [self launchSpecLocked:spec error:errorOut];
  }
}

- (BOOL)startTarget:(NSString *)target error:(NSString **)errorOut {
  return [self kickstartTarget:target killFirst:NO error:errorOut];
}

- (BOOL)stopTarget:(NSString *)target error:(NSString **)errorOut {
  @synchronized(self) {
    JBLaunchDaemonSpec *spec = [self findSpecForTargetLocked:target];
    if (!spec) {
      if (errorOut) *errorOut = [NSString stringWithFormat:@"Could not find service: %@", target];
      return NO;
    }
    NSNumber *pidNum = _pids[spec.label];
    if (pidNum) {
      [self stopPidLocked:(pid_t)pidNum.intValue];
      [_pids removeObjectForKey:spec.label];
      _lastExit[spec.label] = @0;
    }
    return YES;
  }
}

- (NSString *)listOutputForTarget:(NSString *)targetOpt found:(BOOL *)foundOut {
  if (foundOut) *foundOut = YES;
  @synchronized(self) {
    [self reapAndSuperviseLocked:NO];
    if (targetOpt.length) {
      JBLaunchDaemonSpec *spec = [self findSpecForTargetLocked:targetOpt];
      if (!spec) {
        if (foundOut) *foundOut = NO;
        return @"";
      }
      NSNumber *pidNum = _pids[spec.label];
      NSNumber *st = _lastExit[spec.label];
      return [NSString stringWithFormat:@"{\n\t\"Label\" = \"%@\";\n\t\"PID\" = %@;\n\t\"LastExitStatus\" = %d;\n}\n",
                                        spec.label, pidNum ? pidNum.stringValue : @"0", st ? st.intValue : 0];
    }
    NSMutableString *out = [NSMutableString stringWithString:@"PID\tStatus\tLabel\n"];
    NSArray<NSString *> *labels = [_specs.allKeys sortedArrayUsingSelector:@selector(compare:)];
    for (NSString *label in labels) {
      NSNumber *pidNum = _pids[label];
      NSNumber *st = _lastExit[label];
      [out appendFormat:@"%@\t%d\t%@\n", pidNum ? pidNum.stringValue : @"-", st ? st.intValue : 0, label];
    }
    return out;
  }
}

- (NSUInteger)reapAndSuperviseLocked:(BOOL)allowRestart {
  NSUInteger reaped = 0;
  uint64_t now = jbMonotonicSeconds();
  NSArray<NSString *> *running = _pids.allKeys;
  for (NSString *label in running) {
    pid_t pid = (pid_t)[_pids[label] intValue];
    int status = 0;
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == 0) continue;
    int exitCode = 0;
    if (r == pid) {
      if (WIFEXITED(status)) exitCode = WEXITSTATUS(status);
      else if (WIFSIGNALED(status)) exitCode = 128 + WTERMSIG(status);
    }
    _lastExit[label] = @(exitCode);
    [_pids removeObjectForKey:label];
    ++reaped;

    JBLaunchDaemonSpec *spec = _specs[label];
    if (!allowRestart || !spec || spec.disabled || [_unloaded containsObject:label]) continue;
    BOOL wantsRestart = spec.keepAlive || (spec.keepAliveOnCrash && exitCode != 0);
    if (!wantsRestart) continue;
    uint64_t last = [_lastLaunchAt[label] unsignedLongLongValue];
    if (now >= last && (now - last) >= (uint64_t)spec.throttleSeconds) {
      (void)[self launchSpecLocked:spec error:nil];
    }
  }
  if (allowRestart) {
    for (NSString *label in _specs.allKeys) {
      if (_pids[label] || [_unloaded containsObject:label]) continue;
      JBLaunchDaemonSpec *spec = _specs[label];
      if (!spec || spec.disabled) continue;
      BOOL hasExited = _lastExit[label] != nil;
      BOOL wantsRestart = spec.keepAlive || (spec.keepAliveOnCrash && hasExited && _lastExit[label].intValue != 0);
      if (!wantsRestart) continue;
      uint64_t last = [_lastLaunchAt[label] unsignedLongLongValue];
      if (now >= last && (now - last) >= (uint64_t)spec.throttleSeconds) {
        (void)[self launchSpecLocked:spec error:nil];
      }
    }
  }
  return reaped;
}

- (NSUInteger)reapAndSupervise {
  @synchronized(self) {
    return [self reapAndSuperviseLocked:YES];
  }
}

- (void)startWatchdog {
  @synchronized(self) {
    if (_watchdogStarted) return;
    _watchdogStarted = YES;
  }
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    for (;;) {
      @synchronized(self) {
        if (!_watchdogStarted) break;
        [self reapAndSuperviseLocked:YES];
      }
      sleep(1);
    }
  });
}

- (void)stopAll {
  NSDictionary<NSString *, NSNumber *> *copy;
  @synchronized(self) {
    _watchdogStarted = NO;
    copy = [_pids copy];
    [_pids removeAllObjects];
  }
  for (NSString *label in copy) {
    [self stopPidLocked:(pid_t)[copy[label] intValue]];
  }
}

@end

#endif
