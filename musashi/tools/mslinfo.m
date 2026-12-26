// mslinfo: compile an MSL file at runtime and print pipeline register-pressure proxies.
// usage: mslinfo file.metal [entry] [fc_index=uint ...]
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
int main(int argc, const char **argv) {
  @autoreleasepool {
    if (argc < 2) { fprintf(stderr, "usage\n"); return 1; }
    NSError *err = nil;
    NSString *src = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[1]] encoding:NSUTF8StringEncoding error:&err];
    if (!src) { fprintf(stderr, "read fail\n"); return 1; }
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    MTLCompileOptions *opt = [MTLCompileOptions new];
    opt.fastMathEnabled = NO;
    id<MTLLibrary> lib = [dev newLibraryWithSource:src options:opt error:&err];
    if (!lib) { fprintf(stderr, "compile fail: %s\n", err.localizedDescription.UTF8String); return 1; }
    NSString *entry = argc > 2 ? [NSString stringWithUTF8String:argv[2]] : lib.functionNames.firstObject;
    MTLFunctionConstantValues *fcv = [MTLFunctionConstantValues new];
    id<MTLFunction> base = [lib newFunctionWithName:entry];
    NSDictionary<NSString *, MTLFunctionConstant *> *consts = base.functionConstantsDictionary;
    for (int i = 3; i < argc; i++) {
      unsigned idx; unsigned val;
      if (sscanf(argv[i], "%u=%u", &idx, &val) != 2) continue;
      MTLDataType type = MTLDataTypeUInt;
      for (MTLFunctionConstant *c in consts.allValues) if (c.index == idx) type = c.type;
      if (type == MTLDataTypeBool) { bool b = val != 0; [fcv setConstantValue:&b type:type atIndex:idx]; }
      else [fcv setConstantValue:&val type:type atIndex:idx];
    }
    id<MTLFunction> fn = [lib newFunctionWithName:entry constantValues:fcv error:&err];
    if (!fn) { fprintf(stderr, "fn fail: %s\n", err.localizedDescription.UTF8String); return 1; }
    id<MTLComputePipelineState> ps = [dev newComputePipelineStateWithFunction:fn error:&err];
    if (!ps) { fprintf(stderr, "pso fail: %s\n", err.localizedDescription.UTF8String); return 1; }
    printf("entry %s maxThreads %lu simdWidth %lu tgmem %lu\n", entry.UTF8String, (unsigned long)ps.maxTotalThreadsPerThreadgroup,
           (unsigned long)ps.threadExecutionWidth, (unsigned long)ps.staticThreadgroupMemoryLength);
  }
  return 0;
}
