# vendor

`asmjit/`: AsmJit 1.21.0 (zlib licence, `asmjit/LICENSE-asmjit.md`: upstream's `LICENSE.md`, which its headers name, renamed), the AArch64 assembler used by the
SHARC JIT (`sharc_jit.cpp`). Copied unmodified from upstream (core, arm and support sources and the
top-level headers only; the x86 backend and UniCompiler are left out). Built by `vverb/CMakeLists.txt` with `ASMJIT_STATIC ASMJIT_NO_X86 ASMJIT_NO_COMPILER ASMJIT_NO_BUILDER`.
