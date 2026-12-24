#!/bin/sh
# The metal2 bridge as a static library for iOS arm64, on Linux: metal2vulkan at the pin with tools/metal2/bridge/patches, and the
# bridge over it.
#
#   metal2-bridge.sh        (from the repository's root; M2V_REPO, M2V_PIN, RUST in the environment)
#
# Makes bridge-ios/libnative_metal_bridge.a and bridge-ios/made. Rust asks nothing of Apple's SDK for a library that is not linked
# yet; the one file of assembler in it (sha2's) needs a clang and no headers. Linking is the Mac's (metal2.yml).
set -eu
rustup toolchain install "$RUST" --profile minimal --component llvm-tools --target aarch64-apple-ios
# It only assembles the self-test's programs (selftest in NativeMetalBridge.rs, mtltest), not CoreAnimation's code.
LLVM=$(rustup run "$RUST" rustc --print sysroot)/lib/rustlib/x86_64-unknown-linux-gnu/bin
git clone -q --filter=blob:none "$M2V_REPO" m2v
git -C m2v checkout -q "$M2V_PIN" || { echo "::error::metal2vulkan pin $M2V_PIN not found"; exit 1; }
git -C m2v log --oneline -1
for p in tools/metal2/bridge/patches/*.patch; do
	git -C m2v apply --whitespace=nowarn "$PWD/$p" || { echo "::error::patch $(basename "$p") does not apply"; exit 1; }
	echo "applied $(basename "$p")"
done
OUT=$PWD/m2v-bridge
mkdir -p "$OUT/no-sdk" bridge-ios
FIXTURES=m2v/crates/metal2vulkan-validation/fixtures/public
"$LLVM/llvm-as" -o "$OUT/runtime_examples.air" $FIXTURES/examples/runtime_examples.ll
"$LLVM/llvm-as" -o "$OUT/function_constant.air" $FIXTURES/kernel_function_constant_gate_fold.ll
printf '#!/bin/sh\nexec clang -target arm64-apple-ios16.0 -nostdinc "$@"\n' > "$OUT/cc"
chmod +x "$OUT/cc"
cat > "$OUT/Cargo.toml" <<EOF
[package]
name = "native-metal-bridge"
version = "0.1.0"
edition = "2024"
rust-version = "1.98"
[workspace]
[lib]
crate-type = ["staticlib"]
path = "$PWD/tools/metal2/bridge/NativeMetalBridge.rs"
[dependencies]
metal2vulkan = { path = "$PWD/m2v/crates/metal2vulkan", features = ["ash"] }
metal2vulkan-runtime = { path = "$PWD/m2v/crates/metal2vulkan-runtime" }
libc = "0.2"
sha2 = { version = "0.10", features = ["asm"] }
[profile.release]
panic = "unwind"
debug = 1
# metal19 (fps, fetchult68: this library's own code is ~60 % of CoreAnimation's display thread): ThinLTO across
# the bridge, the runtime and metal2vulkan, so calls between the crates can be inlined
lto = "thin"
EOF
# metal19: ARMv8.1 atomics (LSE), which the phone's Cortex-A75 and A55 both have: Arc and Mutex without load/store-exclusive loops.
# The iOS target's default CPU (apple-a7) has none. Target code only, not build scripts.
export NMB_FIXTURE_AIR="$OUT/runtime_examples.air" NMB_FC_AIR="$OUT/function_constant.air" IPHONEOS_DEPLOYMENT_TARGET=16.0
export SDKROOT="$OUT/no-sdk" CC_aarch64_apple_ios="$OUT/cc" AR_aarch64_apple_ios="$LLVM/llvm-ar"
export CARGO_TARGET_AARCH64_APPLE_IOS_RUSTFLAGS="-C target-feature=+lse"
cargo +"$RUST" build --release --manifest-path "$OUT/Cargo.toml" --target aarch64-apple-ios --target-dir "$OUT/target" \
	> bridge-build.log 2>&1 || {
	grep -E "^error" -A8 bridge-build.log | head -80
	grep -E "^error" bridge-build.log | sort -u | head -20 | sed 's/^/::error::bridge: /'
	exit 1
}
cp "$OUT/target/aarch64-apple-ios/release/libnative_metal_bridge.a" bridge-ios/
echo "metal2vulkan $M2V_PIN, rust $RUST, $(sha256sum bridge-ios/libnative_metal_bridge.a)" > bridge-ios/made
