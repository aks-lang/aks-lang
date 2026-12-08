# Appendix A: Complete Built-in & Standard Library API Reference

This appendix provides an exhaustive, categorized reference for all built-in functions, native dispatch methods, and standard library modules in the AKS runtime.

---

## A.1 Core Math, Trigonometry & Numerics

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `SquareRoot` / `sqrt` | `SquareRoot(x: float)` | `float` | Returns the square root $\sqrt{x}$. |
| `Absolute` / `abs` | `Absolute(x: int \| float)` | `int \| float` | Returns the absolute value $\|x\|$. |
| `Power` / `pow` | `Power(base, exp)` | `float` | Computes $\text{base}^{\text{exp}}$. |
| `sin` | `sin(rad: float)` | `float` | Trigonometric sine of angle in radians. |
| `cos` | `cos(rad: float)` | `float` | Trigonometric cosine of angle in radians. |
| `tan` | `tan(rad: float)` | `float` | Trigonometric tangent of angle in radians. |
| `log` | `log(x: float)` | `float` | Natural logarithm $\ln(x)$. |
| `Ceiling` / `ceil` | `Ceiling(x: float)` | `int` | Smallest integer greater than or equal to $x$. |
| `floor` | `floor(x: float)` | `int` | Largest integer less than or equal to $x$. |
| `round` | `round(x: float)` | `int` | Rounds float to nearest integer. |
| `trunc` | `trunc(x: float)` | `int` | Truncates decimal part towards zero. |
| `Hypotenuse` | `Hypotenuse(a, b)` | `float` | Returns $\sqrt{a^2 + b^2}$. |
| `cbrt` | `cbrt(x: float)` | `float` | Cube root $\sqrt[3]{x}$. |
| `exp` | `exp(x: float)` | `float` | Exponential $e^x$. |
| `erf` / `erfc` | `erf(x: float)` | `float` | Error function and complementary error function. |
| `tgamma` / `lgamma` | `tgamma(x: float)` | `float` | Gamma function and log-gamma $\ln(\Gamma(x))$. |
| `ToDegrees` | `ToDegrees(rad: float)` | `float` | Converts radians to degrees ($x \times \frac{180}{\pi}$). |
| `ToRadians` | `ToRadians(deg: float)` | `float` | Converts degrees to radians ($x \times \frac{\pi}{180}$). |
| `Minimum` / `min` | `Minimum(a, b)` | `any` | Returns the smaller of two comparable values. |
| `Maximum` / `max` | `Maximum(a, b)` | `any` | Returns the larger of two comparable values. |
| `GreatestCommonDivisor` | `GreatestCommonDivisor(a: int, b: int)` | `int` | Greatest common divisor $\gcd(a, b)$. |
| `LeastCommonMultiple` | `LeastCommonMultiple(a: int, b: int)` | `int` | Least common multiple $\text{lcm}(a, b)$. |
| `Factorial` | `Factorial(n: int)` | `int` | Computes $n!$. |
| `nCr` | `nCr(n: int, r: int)` | `int` | Combinations $\binom{n}{r} = \frac{n!}{r!(n-r)!}$. |
| `nPr` | `nPr(n: int, r: int)` | `int` | Permutations $P(n, r) = \frac{n!}{(n-r)!}$. |
| `IsPrime` | `IsPrime(n: int)` | `bool` | Deterministic small-integer primality test. |
| `BigIntAdd` | `BigIntAdd(a: str, b: str)` | `str` | Arbitrary-precision integer addition. |
| `BigIntSub` | `BigIntSub(a: str, b: str)` | `str` | Arbitrary-precision integer subtraction. |
| `BigIntMul` | `BigIntMul(a: str, b: str)` | `str` | Arbitrary-precision integer multiplication. |
| `BigIntDiv` | `BigIntDiv(a: str, b: str)` | `str` | Arbitrary-precision integer division. |
| `BigIntCmp` | `BigIntCmp(a: str, b: str)` | `int` | Compares big integers ($-1, 0, 1$). |
| `ComplexNewC` | `ComplexNewC(re: float, im: float)` | `Complex128` | Creates a new Complex128 struct (`.re`, `.im`). |
| `ComplexAddC` | `ComplexAddC(z1, z2)` | `Complex128` | Complex addition: $(a+bi) + (c+di)$. |
| `ComplexMulC` | `ComplexMulC(z1, z2)` | `Complex128` | Complex multiplication: $(a+bi) \times (c+di)$. |
| `ComplexDivC` | `ComplexDivC(z1, z2)` | `Complex128` | Complex division: $(a+bi) / (c+di)$. |
| `ComplexAbsC` | `ComplexAbsC(z)` | `float` | Complex magnitude $\sqrt{\text{re}^2 + \text{im}^2}$. |
| `ComplexArgC` | `ComplexArgC(z)` | `float` | Complex phase angle $\text{atan2}(\text{im}, \text{re})$. |
| `ComplexConjC` | `ComplexConjC(z)` | `Complex128` | Complex conjugate: $\text{re} - i \cdot \text{im}$. |
| `ComplexExpC` | `ComplexExpC(z)` | `Complex128` | Complex exponential $e^z$. |
| `ComplexSqrtC` | `ComplexSqrtC(z)` | `Complex128` | Principal complex square root. |
| `ComplexPowC` | `ComplexPowC(z, p: float)` | `Complex128` | Complex power $z^p$. |
| `ComplexLogC` | `ComplexLogC(z)` | `Complex128` | Complex natural logarithm $\ln(z)$. |
| `RationalNewC` | `RationalNewC(p: int, q: int)` | `Rational` | Creates an exact fraction $\frac{p}{q}$. |
| `RationalAddC` | `RationalAddC(r1, r2)` | `Rational` | Exact fraction addition with GCD reduction. |
| `RationalSubC` | `RationalSubC(r1, r2)` | `Rational` | Exact fraction subtraction. |
| `RationalMulC` | `RationalMulC(r1, r2)` | `Rational` | Exact fraction multiplication. |
| `RationalDivC` | `RationalDivC(r1, r2)` | `Rational` | Exact fraction division. |
| `RationalSimplifyC` | `RationalSimplifyC(r)` | `Rational` | Reduces fraction to simplest terms. |
| `FftForwardC` | `FftForwardC(real_arr, imag_arr)` | `struct` | Forward Radix-2 Fast Fourier Transform. |
| `FftInverseC` | `FftInverseC(real_arr, imag_arr)` | `struct` | Inverse Radix-2 Fast Fourier Transform. |
| `StatMeanC` | `StatMeanC(arr: [float])` | `float` | Arithmetic mean of dataset. |
| `StatVarianceC` | `StatVarianceC(arr: [float])` | `float` | Sample variance of dataset. |
| `StatStdDevC` | `StatStdDevC(arr: [float])` | `float` | Standard deviation of dataset. |
| `StatSkewnessC` | `StatSkewnessC(arr: [float])` | `float` | Third standardized moment (skewness). |
| `StatKurtosisC` | `StatKurtosisC(arr: [float])` | `float` | Fourth standardized moment (kurtosis). |
| `StatPercentileC` | `StatPercentileC(arr, p: float)` | `float` | $p$-th percentile value ($0.0 \le p \le 1.0$). |
| `RunningStatsNewC` | `RunningStatsNewC()` | `handle` | Creates a Welford online statistics accumulator. |
| `RunningStatsPushC` | `RunningStatsPushC(h, val: float)` | `nil` | Pushes new sample into running statistics in $O(1)$. |
| `RunningStatsMeanC` | `RunningStatsMeanC(h)` | `float` | Returns current running mean. |
| `RunningStatsVarC` | `RunningStatsVarC(h)` | `float` | Returns current running variance. |
| `MersenneTwisterNewC` | `MersenneTwisterNewC(seed: int)` | `handle` | Initializes MT19937 64-bit RNG. |
| `MersenneTwisterNextC` | `MersenneTwisterNextC(h)` | `int` | Generates 64-bit unsigned pseudo-random integer. |
| `MersenneTwisterUniformC`| `MersenneTwisterUniformC(h)` | `float` | Generates uniform float in $[0.0, 1.0)$. |
| `MillerRabinC` | `MillerRabinC(n: int, rounds: int)` | `bool` | Miller-Rabin probabilistic primality test. |
| `LinearSolveC` | `LinearSolveC(flat_matrix, b_vec)` | `[float]` | Solves linear equation system $A\mathbf{x} = \mathbf{b}$ via LU. |
| `GaussQuadC` | `GaussQuadC(fn_ptr, a, b, order)` | `float` | Gauss-Legendre quadrature numerical integration. |
| `LagrangeInterpC` | `LagrangeInterpC(xs, ys, target_x)` | `float` | Lagrange polynomial interpolation. |
| `SplineInterpC` | `SplineInterpC(xs, ys, target_x)` | `float` | Natural cubic spline interpolation. |
| `FastMatrixIdentity` | `FastMatrixIdentity(n: int)` | `[float]` | Generates $N \times N$ identity matrix. |
| `FastMatrixMultiply` | `FastMatrixMultiply(A, B, N)` | `[float]` | Fast row-major matrix product. |
| `FastMatrixTranspose`| `FastMatrixTranspose(A, rows, cols)`| `[float]` | Transposes $M \times N$ matrix. |
| `MatrixLuRaw` | `MatrixLuRaw(A, n: int)` | `struct` | In-place LU factorization with permutation vector. |
| `MatrixCholeskyRaw`| `MatrixCholeskyRaw(A, n: int)` | `[float]` | Cholesky decomposition $L L^T$ for positive-definite matrices. |
| `MatrixInverseRaw` | `MatrixInverseRaw(A, n: int)` | `[float]` | Computes matrix inverse $A^{-1}$. |
| `Math.Clamp` / `clamp` | `Math.Clamp(val, min, max)` | `any` | Restricts value within `[min, max]` interval. |
| `Math.Lerp` / `lerp` | `Math.Lerp(a, b, t: float)` | `float` | Linear interpolation between $a$ and $b$ by weight $t$. |
| `Math.Mean` / `Mean` | `Math.Mean(arr: [float])` | `float` | Computes arithmetic mean of dataset. |
| `Math.Median` / `Median` | `Math.Median(arr: [float])` | `float` | Returns median value of dataset. |
| `Math.Variance` / `Variance` | `Math.Variance(arr: [float])` | `float` | Computes sample variance of dataset. |
| `Math.StdDev` / `StdDev` | `Math.StdDev(arr: [float])` | `float` | Computes standard deviation $\sigma$. |
| `Math.Quantile` / `Quantile` | `Math.Quantile(arr, q: float)` | `float` | Computes $q$-quantile ($0.0 \le q \le 1.0$) with linear interpolation. |
| `Math.Mode` / `Mode` | `Math.Mode(arr: [any])` | `any` | Returns most frequently occurring element in collection. |

---

## A.2 Data Structures & Collection APIs

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `Length` / `len` | `Length(container)` | `int` | Element count in array, string, or map. |
| `Push` / `append` | `Push(arr, item)` | `nil` | Appends item to dynamic array. |
| `Pop` / `pop` | `Pop(arr)` | `any` | Removes and returns last element from array. |
| `Insert` / `insert` | `Insert(arr, idx, item)` | `nil` | Inserts element at index `idx`. |
| `RemoveAt` / `remove` | `RemoveAt(arr, idx)` | `any` | Removes element at index `idx`. |
| `Slice` / `slice` | `Slice(arr, start, end)` | `array` | Extracts subarray from `start` to `end`. |
| `Reverse` | `Reverse(arr)` | `nil` | In-place array element reversal. |
| `Sort` | `Sort(arr)` | `nil` | In-place array quicksort. |
| `Join` | `Join(arr, delimiter: str)` | `str` | Concatenates elements with delimiter. |
| `Set` | `Set()` | `Set` | High-performance hash set (`.Add()`, `.Remove()`, `.Has()`, `.Size()`, `.Values()`). |
| `Deque` | `Deque()` | `Deque` | Double-ended queue (`.PushFront()`, `.PushBack()`, `.PopFront()`, `.PopBack()`). |
| `PriorityQueue` | `PriorityQueue()` | `PriorityQueue` | Binary heap priority queue (`.Push()`, `.Pop()`, `.Peek()`, `.Size()`). |
| `weak` | `weak(target)` | `WeakRef` | Weak reference to struct or array (`.Alive()`, `.Upgrade() -> Option`). |
| `split` | `split(s: str, delim: str)` | `[str]` | Splits string into array by delimiter string. |
| `lines` | `lines(s: str)` | `[str]` | Splits string into lines handling `\n` and `\r\n`. |
| `chars` | `chars(s: str)` | `[str]` | Splits string into individual character array. |
| `trim` | `trim(s: str)` | `str` | Trims leading and trailing whitespace. |
| `trim_start` | `trim_start(s: str)` | `str` | Trims leading whitespace. |
| `trim_end` | `trim_end(s: str)` | `str` | Trims trailing whitespace. |
| `repeat_str` / `repeat` | `repeat_str(s: str, count: int)` | `str` | Repeats string `count` times. |
| `insert_at` | `insert_at(arr, idx, item)` | `nil` | Inserts element at index `idx` (alias for `insert`). |
| `remove_at` | `remove_at(arr, idx)` | `any` | Removes and returns element at index `idx` (alias for `remove`). |
| `LRUCache` | `LRUCache(capacity: int)` | `LRUCache` | Least Recently Used cache (`.Put(k, v)`, `.Get(k)`, `.Has(k)`, `.Remove(k)`, `.Keys()`, `.Size()`, `.Clear()`). |
| `BitSet` | `BitSet(size: int)` | `BitSet` | Dynamic bitset (`.Set(b)`, `.Clear(b)`, `.Get(b)`, `.Toggle(b)`, `.CountOnes()`, `.ToArray()`, `.And()`, `.Or()`, `.Xor()`, `.Not()`). |
| `Logger` | `Logger(name, min_lvl, fmt)` | `Logger` | Multi-level diagnostic logger (`.Debug()`, `.Info()`, `.Warn()`, `.Error()`, `.Fatal()`, `.SetLevel()`, `.SetFormat()`). |
| `ToJson` | `ToJson(val: any)` | `str` | Serializes any primitive, struct, array, or map to JSON string. |
| `FromJson` | `FromJson(json: str)` | `any` | Deserializes JSON string into native values/maps/arrays. |
| `CancellationToken` | `CancellationToken()` | `CancellationToken` | Cooperative task cancellation token (`.Cancel()`, `.IsCancellationRequested()`, `.Register()`). |
| `FenwickNewC` | `FenwickNewC(size: int)` | `handle` | Creates Binary Indexed Tree. |
| `FenwickUpdateC` | `FenwickUpdateC(h, idx, val)` | `nil` | Point addition in $O(\log N)$. |
| `FenwickQueryC` | `FenwickQueryC(h, idx)` | `int` | Prefix sum query in $O(\log N)$. |
| `SegTreeNewC` | `SegTreeNewC(size: int)` | `handle` | Creates Dynamic Segment Tree. |
| `SegTreeUpdateC` | `SegTreeUpdateC(h, idx, val)` | `nil` | Segment tree point update in $O(\log N)$. |
| `SegTreeQueryC` | `SegTreeQueryC(h, left, right)` | `int` | Range sum query in $O(\log N)$. |
| `DSUNewC` | `DSUNewC(size: int)` | `handle` | Creates Disjoint Set Union structure. |
| `DSUUnionC` | `DSUUnionC(h, a, b)` | `nil` | Merges sets containing $a$ and $b$. |
| `DSUFindC` | `DSUFindC(h, a)` | `int` | Returns representative root of set containing $a$. |
| `DSUSameC` | `DSUSameC(h, a, b)` | `bool` | Tests if $a$ and $b$ are in the same set. |
| `MinMaxHeapNewC` | `MinMaxHeapNewC()` | `handle` | Creates double-ended Min-Max Priority Heap. |
| `MinMaxHeapPushC` | `MinMaxHeapPushC(h, val)` | `nil` | Inserts value into Min-Max heap in $O(\log N)$. |
| `MinMaxHeapPopMinC` | `MinMaxHeapPopMinC(h)` | `int` | Pops smallest element in $O(\log N)$. |
| `MinMaxHeapPopMaxC` | `MinMaxHeapPopMaxC(h)` | `int` | Pops largest element in $O(\log N)$. |
| `SkipListNewC` | `SkipListNewC()` | `handle` | Creates multi-level probabilistic SkipList. |
| `SkipListInsertC` | `SkipListInsertC(h, key, val)` | `nil` | Inserts key-value pair in $O(\log N)$. |
| `SkipListContainsC`| `SkipListContainsC(h, key)` | `bool` | Searches for key in $O(\log N)$. |
| `SkipListDeleteC` | `SkipListDeleteC(h, key)` | `nil` | Deletes key in $O(\log N)$. |
| `TreapNewC` | `TreapNewC()` | `handle` | Creates Cartesian randomized binary search tree. |
| `TreapInsertC` | `TreapInsertC(h, key, val)` | `nil` | Inserts key in $O(\log N)$. |
| `TreapContainsC` | `TreapContainsC(h, key)` | `bool` | Looks up key in $O(\log N)$. |
| `TreapDeleteC` | `TreapDeleteC(h, key)` | `nil` | Deletes key from Treap. |
| `CuckooFilterNewC` | `CuckooFilterNewC(cap: int)` | `handle` | Creates Cuckoo probabilistic membership filter. |
| `CuckooFilterInsertC`| `CuckooFilterInsertC(h, item)`| `nil` | Inserts fingerprint into bucket table. |
| `CuckooFilterContainsC`|`CuckooFilterContainsC(h, item)`|`bool` | Tests set membership in $O(1)$. |
| `CuckooFilterDeleteC`| `CuckooFilterDeleteC(h, item)`| `nil` | Deletes element from filter in $O(1)$. |
| `FastBloomFilterNewC`| `FastBloomFilterNewC(cap: int)`| `handle` | Creates fast standard Bloom Filter. |
| `FastBloomFilterAddC`| `FastBloomFilterAddC(h, item)` | `nil` | Hashes and adds item to bit filter. |
| `FastBloomFilterCheckC`|`FastBloomFilterCheckC(h, item)`|`bool` | Tests item membership with low false positive. |
| `HamtMapNewC` | `HamtMapNewC()` | `handle` | Creates persistent Hash Array Mapped Trie. |
| `HamtMapInsertC` | `HamtMapInsertC(h, key, val)` | `handle` | Inserts key returning new persistent HAMT root. |
| `HamtMapGetC` | `HamtMapGetC(h, key)` | `any` | Looks up value in HAMT in $O(1)$. |
| `SuffixArrayBuildC` | `SuffixArrayBuildC(text: str)` | `handle` | Constructs Suffix Array for string. |
| `SuffixArraySearchC`| `SuffixArraySearchC(text, sa, pattern)`| `int` | Binary searches pattern in $O(M \log N)$. |
| `SuffixArrayLcpC` | `SuffixArrayLcpC(h)` | `[int]` | Computes Longest Common Prefix array. |
| `WaveletTreeNewC` | `WaveletTreeNewC(arr: [int])` | `handle` | Constructs succinct Wavelet Tree. |
| `WaveletTreeRankC` | `WaveletTreeRankC(h, val, end)` | `int` | Counts frequency of `val` in prefix `[0..end]`. |
| `RadixTreeNewC` | `RadixTreeNewC()` | `handle` | Constructs compressed Radix Tree for prefix routing. |
| `RadixTreeInsertC` | `RadixTreeInsertC(h, key, val)` | `nil` | Inserts key into Radix Tree. |
| `RadixTreeFindC` | `RadixTreeFindC(h, key)` | `any` | Looks up key in Radix Tree. |
| `CircularByteBufferNewC`| `CircularByteBufferNewC(cap)` | `handle` | Creates high-speed FIFO circular ring byte buffer. |
| `CircularByteBufferWriteC`|`CircularByteBufferWriteC(h, data)`|`int` | Pushes bytes into circular buffer. |
| `CircularByteBufferReadC`|`CircularByteBufferReadC(h, len)`|`[int]` | Reads bytes out of circular buffer. |
| `BitSet256NewC` | `BitSet256NewC()` | `handle` | Creates 256-bit SIMD-aligned BitSet. |
| `BitSet256SetC` | `BitSet256SetC(h, bit_idx)` | `nil` | Sets bit index (0..255). |
| `BitSet256TestC`| `BitSet256TestC(h, bit_idx)`| `bool` | Tests bit state. |

---

## A.3 Cryptography, Hashing & Security APIs

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `CryptoCrc32C` | `CryptoCrc32C(bytes: [int])` | `int` | Computes IEEE 802.3 32-bit CRC. |
| `CryptoXxHashC` | `CryptoXxHashC(bytes: [int])` | `int` | Computes xxHash3 64-bit non-cryptographic hash. |
| `CryptoSipHash` | `CryptoSipHash(bytes, k0, k1)` | `int` | Computes SipHash-2-4 keyed hash. |
| `CryptoSha256` | `CryptoSha256(data: str \| [int])` | `str` | Computes SHA-256 cryptographic digest. |
| `CryptoSha512_256` | `CryptoSha512_256(data)` | `str` | Computes SHA-512/256 digest. |
| `CryptoSha3` | `CryptoSha3(data)` | `str` | Computes SHA-3 (Keccak-256) digest. |
| `CryptoBlake2` | `CryptoBlake2(data)` | `str` | Computes BLAKE2b 256-bit digest. |
| `MD5` | `MD5(data: str)` | `str` | Computes legacy MD5 message digest. |
| `Scrypt` | `Scrypt(pwd, salt, N, r, p, len)`| `str` | Memory-hard Scrypt key derivation. |
| `CryptoHmac` | `CryptoHmac(key, message)` | `str` | Computes HMAC-SHA256 authentication tag. |
| `CryptoCmacAes` | `CryptoCmacAes(key, message)` | `str` | Computes CMAC-AES authentication code. |
| `CryptoPbkdf2C` | `CryptoPbkdf2C(pwd, salt, iters, len)` | `[int]` | Derives cryptographic key via PBKDF2. |
| `CryptoArgon2` | `CryptoArgon2(pwd, salt, mem, iters)` | `str` | Computes Argon2id password hash. |
| `CryptoHkdf` | `CryptoHkdf(ikm, salt, info, len)` | `[int]` | Derives subkeys via RFC 5869 HKDF. |
| `CryptoAesCbcEncryptC`| `CryptoAesCbcEncryptC(k, iv, txt)`| `[int]` | Encrypts plaintext with AES-CBC & PKCS#7. |
| `CryptoAesCbcDecryptC`| `CryptoAesCbcDecryptC(k, iv, data)`| `str` | Decrypts ciphertext with AES-CBC & PKCS#7. |
| `CryptoChaCha20` | `CryptoChaCha20(k, nonce, data)` | `[int]` | Encrypts/decrypts with ChaCha20 stream cipher. |
| `CryptoXChaCha20Poly1305`| `CryptoXChaCha20Poly1305(k, n, d, aad)`| `[int]` | Authenticated encryption via XChaCha20-Poly1305. |
| `CryptoX25519C` | `CryptoX25519C(priv, pub)` | `[int]` | Computes Curve25519 / X25519 shared secret. |
| `CryptoEd25519Sign` | `CryptoEd25519Sign(priv, msg)` | `str` | Signs document using Ed25519 private key. |
| `CryptoEd25519Verify`| `CryptoEd25519Verify(pub, msg, sig)`| `bool` | Verifies Ed25519 digital signature. |
| `CryptoTotpC` | `CryptoTotpC(secret_b32, step)` | `str` | Generates RFC 6238 6-digit TOTP token. |
| `SecureRandom` | `SecureRandom()` | `float` | Cryptographically secure random float in $[0.0, 1.0)$. |
| `SecureRandomBytes`| `SecureRandomBytes(count: int)`| `[int]` | Generates CSPRNG random byte array. |
| `SecureRandomI64` | `SecureRandomI64()` | `int` | Generates 64-bit signed cryptographic random integer. |
| `SecureRandomUuid`| `SecureRandomUuid()` | `str` | Generates RFC 4122 v4 UUID string. |

---

## A.4 SIMD Hardware Acceleration & Bit Operations

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `SimdDotProductFmaC` | `SimdDotProductFmaC(a, b)` | `float` | AVX2 Fused Multiply-Add vector dot product. |
| `SimdMatrixMultiplyC`| `SimdMatrixMultiplyC(A, B, N)` | `[float]` | Tiled AVX2 matrix multiplication ($N \times N$). |
| `SimdCrc32cC` | `SimdCrc32cC(bytes: [int])` | `int` | SSE4.2 hardware-accelerated CRC32C. |
| `SimdBitScanFwdC` | `SimdBitScanFwdC(mask: int)` | `int` | Finds least significant set bit (`_BitScanForward64`). |
| `SimdBitScanRevC` | `SimdBitScanRevC(mask: int)` | `int` | Finds most significant set bit (`_BitScanReverse64`). |
| `SimdVec16u8SaturatingAddC`| `SimdVec16u8SaturatingAddC(a, b)`| `[int]` | 16-lane 8-bit unsigned saturating vector addition. |
| `SimdBroadcastF64C` | `SimdBroadcastF64C(val: float)`| `Vec4d` | Broadcasts float across all 4 lanes of a Vec4d. |
| `SimdConvertI32ToF32C`| `SimdConvertI32ToF32C(arr)` | `[float]`| Converts 8 x int32 to 8 x float32 in hardware. |
| `SimdStringMatchC` | `SimdStringMatchC(haystack, needle)`| `int` | 32-byte AVX2 parallel substring search. |
| `FastBmi2PextC` | `FastBmi2PextC(src, mask)` | `int` | BMI2 parallel bit extract (`PEXT`). |
| `FastBmi2PdepC` | `FastBmi2PdepC(src, mask)` | `int` | BMI2 parallel bit deposit (`PDEP`). |
| `BitClz` | `BitClz(val: int)` | `int` | Count leading zeros in 64-bit integer. |
| `BitCtz` | `BitCtz(val: int)` | `int` | Count trailing zeros in 64-bit integer. |
| `BitByteSwap` | `BitByteSwap(val: int)` | `int` | Reverses byte order (endian swap). |
| `BitRotl` / `BitRotr`| `BitRotl(val, shift)` | `int` | Bitwise circular rotation left / right. |

---

## A.5 Networking, Sockets & Web Protocols

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `SocketConnectSync` | `SocketConnectSync(host, port)`| `int` | Connects TCP socket synchronously, returning handle. |
| `SocketAcceptSync` | `SocketAcceptSync(server_h)` | `int` | Accepts incoming client TCP connection. |
| `SocketSendSync` | `SocketSendSync(sock, data)` | `int` | Sends payload synchronously across TCP socket. |
| `SocketReceiveSync` | `SocketReceiveSync(sock, max_len)`| `str` | Receives up to `max_len` bytes from TCP socket. |
| `SocketClose` | `SocketClose(sock)` | `nil` | Closes socket descriptor. |
| `UdpMulticastJoinC` | `UdpMulticastJoinC(sock, group_ip)`| `bool` | Joins IP multicast group (`IP_ADD_MEMBERSHIP`). |
| `UdpMulticastSendC` | `UdpMulticastSendC(sock, ip, port, data)`| `nil` | Transmits datagram to multicast group. |
| `Http11ParserNewC` | `Http11ParserNewC()` | `handle` | Creates HTTP/1.1 stream parser. |
| `Http11ParserFeedC` | `Http11ParserFeedC(h, raw_chunk)`| `struct` | Feeds chunk, returning parsed headers and body. |
| `WsFrameEncodeC` | `WsFrameEncodeC(opcode, data, mask)`| `[int]` | Encodes RFC 6455 WebSocket binary frame. |
| `WsFrameDecodeC` | `WsFrameDecodeC(frame_bytes)` | `struct` | Decodes RFC 6455 WebSocket frame (`.opcode`, `.payload`). |
| `Socks5ConnectC` | `Socks5ConnectC(p_ip, p_port, d_host, d_port)`| `int` | Handshakes with SOCKS5 proxy, establishing tunnel. |
| `SmtpSendC` | `SmtpSendC(h, port, u, p, from, to, subj, body)`| `bool` | Dispatches email via SMTP with EHLO/AUTH. |
| `NtpQueryTimeC` | `NtpQueryTimeC(ntp_server)` | `int` | Queries atomic time via RFC 4330 SNTP/UDP. |
| `DnsResolveRawC` | `DnsResolveRawC(hostname, type)`| `str` | Resolves DNS query record. |
| `IcmpPingSendC` | `IcmpPingSendC(ip_str, timeout_ms)`| `bool` | Sends ICMP IPv4 Echo Request ping. |
| `Icmp6PingSendC` | `Icmp6PingSendC(ipv6_str, timeout_ms)`| `bool` | Sends ICMP IPv6 Echo Request ping. |
| `WinHttpOpenC` | `WinHttpOpenC(user_agent)` | `handle` | Opens Windows WinHTTP session handle. |
| `WinHttpSendRequestC`| `WinHttpSendRequestC(conn, verb, path, body)`| `struct` | Sends HTTPS request and reads response body. |
| `HttpServer` | `HttpServer(port: int)` | `HttpServer` | Async HTTP server with routing (`.Get()`, `.Post()`, `.Put()`, `.Delete()`, `.Use()`, `.Static()`). |
| `Response` | `Response.Text() / .Json() / .Html()` | `HttpResponseObj` | Standard HTTP response builder with status code and headers. |
| `HttpClient` / `Http` | `Http.Get(url) / Http.Post(url, h, b)` | `HttpResponseObj` | Async HTTP client (`.get(url)`, `.post(url, headers, body)`). |

---

## A.6 Windows OS, File System & Kernel Subsystems

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `OsClipboardSetC` / `ClipboardSet` | `OsClipboardSetC(text: str)` | `bool` | Writes text to Windows OS clipboard. |
| `OsClipboardGetC` / `ClipboardGet` | `OsClipboardGetC()` | `str` | Reads text from Windows OS clipboard. |
| `OsClipboardClearC` | `OsClipboardClearC()` | `bool` | Clears Windows OS clipboard buffer. |
| `OsProcessSnapshotC` | `OsProcessSnapshotC()` | `[struct]`| Toolhelp32 process snapshot enumeration. |
| `OsModuleEnumC` | `OsModuleEnumC(pid: int)` | `[str]` | PSAPI enumeration of loaded DLL modules. |
| `OsWindowEnumC` | `OsWindowEnumC()` | `[struct]`| Traverses visible desktop top-level windows. |
| `OsConsoleRawModeC` | `OsConsoleRawModeC(mode: int)` | `int` | Switches between virtual terminal raw and cooked console mode. |
| `OsFiberCreateC` | `OsFiberCreateC(stack_size: int)`| `handle` | Creates Win32 user-mode cooperative Fiber. |
| `OsTokenPrivilegesC` | `OsTokenPrivilegesC()` | `[struct]`| Enumerates process token privileges (e.g. `SeDebugPrivilege`). |
| `OsHeapWalkC` | `OsHeapWalkC()` | `[struct]`| Walks Win32 private heap memory chunks. |
| `OsVirtualProtectC` | `OsVirtualProtectC(addr, size, prot)`| `int` | Modifies page permissions (`VirtualProtect`). |
| `OsVirtualQueryC` | `OsVirtualQueryC(addr)` | `struct` | Queries page memory state (`VirtualQuery`). |
| `OsWow64QueryC` | `OsWow64QueryC()` | `struct` | Queries Wow64 machine architecture attributes. |
| `OsNamedEventCreateC` | `OsNamedEventCreateC(name, manual)`| `handle` | Creates named cross-process synchronization event. |
| `OsNamedEventSetC` | `OsNamedEventSetC(event_h)` | `nil` | Signals named event to listening processes. |
| `OsNamedEventWaitC` | `OsNamedEventWaitC(event_h, timeout)`| `bool` | Waits on named event with timeout in milliseconds. |
| `OsNamedEventCloseC` | `OsNamedEventCloseC(event_h)` | `nil` | Closes named event handle. |
| `NtfsAdsWriteC` | `NtfsAdsWriteC(file, stream, data)`| `int` | Writes to NTFS Alternate Data Stream. |
| `NtfsAdsReadC` | `NtfsAdsReadC(file, stream)` | `str` | Reads from NTFS Alternate Data Stream. |
| `EtwEmitC` | `EtwEmitC(provider_guid, evt_name)`| `bool` | Emits structured telemetry event to ETW. |
| `PdhQueryC` | `PdhQueryC(counter_path: str)` | `float` | Queries Windows PDH real-time performance counter. |
| `FileSystemReadText` / `ReadFile` | `ReadFile(path: str)` | `str` | Reads complete text file. |
| `FileSystemWriteText` / `WriteFile`| `WriteFile(path, text)`| `nil` | Writes text file to disk. |
| `RemoveFile` | `RemoveFile(path: str)` | `bool` | Deletes file from disk. |
| `MakeDirectory` | `MakeDirectory(path: str)` | `bool` | Creates directory on disk. |
| `FileSystemSize` | `FileSystemSize(path: str)` | `int` | Returns file size in bytes. |
| `FileSystemModifiedTime`|`FileSystemModifiedTime(path)` | `int` | Returns file modification epoch timestamp. |
| `FileSystemIsDir` | `FileSystemIsDir(path: str)` | `bool` | Checks if path is a directory. |
| `FileSystemIsFile` | `FileSystemIsFile(path: str)` | `bool` | Checks if path is a regular file. |
| `FileLockAcquireExclusive`|`FileLockAcquireExclusive(file)`| `bool` | Locks file against concurrent access. |
| `FileLockRelease` | `FileLockRelease(file)` | `nil` | Releases file lock. |
| `FileWatcherNew` | `FileWatcherNew(dir_path)` | `handle` | Starts directory filesystem watcher. |
| `FileWatcherPoll` | `FileWatcherPoll(h)` | `[struct]`| Polls for filesystem change notifications. |
| `HardLinkCreate` | `HardLinkCreate(src, dst)` | `bool` | Creates NTFS hardlink. |
| `SymLinkCreateFile` | `SymLinkCreateFile(src, dst)` | `bool` | Creates NTFS file symlink. |
| `ProcessSpawn` | `ProcessSpawn(cmd: str)` | `handle` | Spawns child OS process. |
| `ProcessWait` | `ProcessWait(proc_h)` | `int` | Waits for process termination, returning exit code. |
| `ProcessKill` | `ProcessKill(proc_h)` | `bool` | Forcefully terminates process. |
| `ProcessWorkingSet` | `ProcessWorkingSet(pid: int)` | `int` | Queries process working set size in bytes. |
| `JobObjectCreate` | `JobObjectCreate(name: str)` | `handle` | Creates Windows Job Object for process group management. |
| `JobObjectAssignProcess`|`JobObjectAssignProcess(job, proc)`|`bool` | Assigns child process to Job Object. |
| `JobObjectSetMemoryLimit`|`JobObjectSetMemoryLimit(job, max_bytes)`|`bool`| Sets hard RAM limit for process group. |
| `ZipArchiveCreateC` | `ZipArchiveCreateC(zip_path, files)` | `bool` | Creates PKZIP standard archive containing listed files or struct records. |
| `ZipArchiveListC` | `ZipArchiveListC(zip_path)` | `[str]` | Lists file entry paths stored within a ZIP archive. |
| `ZipArchiveExtractC` | `ZipArchiveExtractC(zip_path, dest_dir)` | `int` | Extracts all member files from ZIP archive to target directory. |
| `File.Open` | `File.Open(path, mode)` | `File` | Opens file stream (`.ReadLine()`, `.ReadBytes()`, `.Write()`, `.Seek()`, `.Close()`). |
| `File.ReadAllText` | `File.ReadAllText(path)` | `str` | Reads entire file into string. |
| `File.WriteAllText` | `File.WriteAllText(path, text)` | `bool` | Atomically writes text string to file. |
| `File.ReadLines` | `File.ReadLines(path)` | `[str]` | Reads file into array of lines. |
| `File.WriteAllLines` | `File.WriteAllLines(path, lines)` | `bool` | Writes array of lines to file. |
| `File.Exists` | `File.Exists(path)` | `bool` | Returns true if file exists on disk. |
| `date_utc` | `date_utc(ts, fmt: str)` | `str` | Formats timestamp according to strftime format in UTC. |
| `DateComponentsUtc` | `DateComponentsUtc(ts)` | `DateParts` | Returns UTC struct with `.year`, `.month`, `.day`, `.hour`, `.minute`, `.second`. |
| `DateComponentsLocal` | `DateComponentsLocal(ts)` | `DateParts` | Returns local timezone struct with date and time components. |
| `DateTime` | `DateTime(ts, is_utc: bool)` | `DateTime` | Datetime struct (`.Year()`, `.Month()`, `.Day()`, `.Format()`, `.ToIsoString()`). |
| `DateTimeNowUtc` | `DateTimeNowUtc()` | `DateTime` | Returns current UTC datetime object. |

---

## A.7 Media, Audio & Graphics

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `WavFileParseC` | `WavFileParseC(filepath: str)` | `struct` | Parses RIFF/WAVE audio headers (`.sample_rate`, `.channels`, `.bit_depth`). |
| `BmpFileParseC` | `BmpFileParseC(filepath: str)` | `struct` | Decodes Windows BMP/DIB image metadata (`.width`, `.height`, `.bpp`). |
| `GdiBitmapCreateC` | `GdiBitmapCreateC(w: int, h: int)` | `struct` | Allocates 32-bit GDI DIB section bitmap (`.w`, `.h`, `.hbmp`, `.hdc`). |
| `GdiBitmapSetPixelC` | `GdiBitmapSetPixelC(bmp, x, y, color_rgb)`| `nil` | Sets RGB pixel color at coordinate $(x, y)$. |
| `GdiBitmapSaveC` | `GdiBitmapSaveC(bmp, filename)` | `bool` | Saves GDI canvas to uncompressed BMP file. |
| `WinmmAudioPlayC` | `WinmmAudioPlayC(pcm_bytes, sample_rate)`| `bool` | Direct low-latency wave audio playback via WinMM `waveOutWrite`. |

---

## A.8 Concurrency, Lock-Free & Memory Reclamation

| Function | Signature | Return | Description |
| :--- | :--- | :--- | :--- |
| `MutexNewC` | `MutexNewC()` | `handle` | Creates mutual exclusion lock. |
| `MutexLockC` | `MutexLockC(mtx)` | `nil` | Acquires exclusive lock. |
| `MutexUnlockC` | `MutexUnlockC(mtx)` | `nil` | Releases exclusive lock. |
| `SharedSpinlockNewC` | `SharedSpinlockNewC()` | `handle` | Creates user-space test-and-set atomic spinlock. |
| `SharedSpinlockLockC` | `SharedSpinlockLockC(spin)` | `nil` | Spins until lock is acquired. |
| `SharedSpinlockUnlockC`| `SharedSpinlockUnlockC(spin)` | `nil` | Releases spinlock. |
| `ThreadBarrierNewC` | `ThreadBarrierNewC(count: int)`| `handle` | Creates thread barrier for `count` threads. |
| `ThreadBarrierWaitC` | `ThreadBarrierWaitC(barrier)` | `nil` | Blocks until all participating threads arrive. |
| `ConditionVariableNewC`| `ConditionVariableNewC()` | `handle` | Creates Condition Variable. |
| `ConditionVariableSignalC`|`ConditionVariableSignalC(cv)` | `nil` | Wakes one thread waiting on condition variable. |
| `ReadWriteLockNewC` | `ReadWriteLockNewC()` | `handle` | Creates Read-Write Lock. |
| `LockFreeStackNewC` | `LockFreeStackNewC()` | `handle` | Creates atomic Treiber stack using CAS. |
| `LockFreeStackPushC` | `LockFreeStackPushC(h, val)` | `nil` | Pushes value atomically to stack head. |
| `LockFreeStackPopC` | `LockFreeStackPopC(h)` | `any` | Pops value atomically from stack head. |
| `MpscQueueNewC` | `MpscQueueNewC(capacity: int)` | `handle` | Creates Multi-Producer Single-Consumer queue. |
| `MpscQueuePushC` | `MpscQueuePushC(h, val)` | `nil` | Pushes task to queue concurrently. |
| `MpscQueuePopC` | `MpscQueuePopC(h)` | `any` | Consumer drains task from queue. |
| `StealingDequeNewC` | `StealingDequeNewC(cap: int)` | `handle` | Creates Chase-Lev Work-Stealing Deque. |
| `StealingDequePushC` | `StealingDequePushC(h, task)` | `nil` | Local worker pushes task to bottom. |
| `StealingDequePopC` | `StealingDequePopC(h)` | `any` | Local worker pops task from bottom (LIFO). |
| `StealingDequeStealC`| `StealingDequeStealC(h)` | `any` | Idle worker steals task from top (FIFO). |
| `HazardPointerDomainNewC`| `HazardPointerDomainNewC(threads)`| `handle` | Initializes Hazard Pointer domain. |
| `HazardPointerAcquireC`| `HazardPointerAcquireC(dom, tid, addr)`| `nil` | Registers hazard pointer protection on node. |
| `HazardPointerReleaseC`| `HazardPointerReleaseC(dom, tid)`| `nil` | Clears hazard pointer slot. |
| `HazardPointerRetireC`| `HazardPointerRetireC(dom, addr)`| `int` | Retires node, scanning hazard list for safe reclamation. |
| `OsIoCompletionPortCreateC`| `OsIoCompletionPortCreateC(threads)`| `handle` | Creates Windows I/O Completion Port (IOCP). |
| `OsIoCompletionPortPostC`| `OsIoCompletionPortPostC(iocp, bytes, key, ov)`| `nil` | Posts completion packet into IOCP queue. |
| `OsIoCompletionPortWaitC`| `OsIoCompletionPortWaitC(iocp, timeout_ms)`| `struct` | Dequeues completion packet (`.bytes`, `.key`, `.overlapped`). |
| `AtomicI64New` | `AtomicI64New(init_val: int)` | `handle` | Creates 64-bit atomic integer. |
| `AtomicI64Load` | `AtomicI64Load(h)` | `int` | Atomic load with sequential consistency. |
| `AtomicI64Store` | `AtomicI64Store(h, val: int)` | `nil` | Atomic store with sequential consistency. |
| `AtomicI64Add` | `AtomicI64Add(h, delta: int)` | `int` | Atomic fetch-and-add. |
| `AtomicI64Cas` | `AtomicI64Cas(h, exp, desired)`| `bool` | Atomic compare-and-swap. |
| `AtomicFence` | `AtomicFence()` | `nil` | Emits full hardware CPU memory fence (`mfence`). |
| `ShmRingNewC` | `ShmRingNewC(name: str, cap: int)`| `struct` | Creates high-speed lock-free SPSC shared-memory ring buffer. |
| `ShmRingPushC` | `ShmRingPushC(ring, data: str)` | `bool` | Enqueues string/byte frame to shared memory ring without locks. |
| `ShmRingPopC` | `ShmRingPopC(ring)` | `str` | Dequeues frame from shared memory ring buffer. |
| `ShmRingAvailableC` | `ShmRingAvailableC(ring)` | `int` | Queries byte payload count available to consume in ring. |
| `ShmRingCloseC` | `ShmRingCloseC(ring)` | `bool` | Unmaps and closes shared memory ring buffer mapping. |
| `nursery` | `nursery (n) { ... }` | `block` | Structured concurrency block with guaranteed scope-bounded auto-join at exit. |
| `NurseryNew` | `NurseryNew()` | `Nursery` | Creates nursery instance managing child fiber lifecycles. |
| `Nursery.Spawn` | `n.Spawn(worker)` | `task` | Spawns worker fiber tracked by nursery scope. |
| `Nursery.SpawnArg` | `n.SpawnArg(worker, arg)` | `task` | Spawns parameterized worker fiber tracked by nursery scope. |
| `Nursery.Track` | `n.Track(task)` | `task` | Registers existing fiber task into nursery tracking list. |
| `Nursery.JoinAll` | `n.JoinAll()` | `array` | Awaits all child fibers and returns results array. |
| `Nursery.CancelAll` | `n.CancelAll()` | `nil` | Proactively signals cancellation to all child fibers. |
| `NurseryWaitAll` | `NurseryWaitAll(n)` | `array` | Runtime auto-join dispatcher emitted at nursery scope exit. |
| `region` | `region (r) { ... }` | `block` | Lexical memory region block with guaranteed $O(1)$ batch cleanup at exit. |
| `RegionNew` | `RegionNew(name: str)` | `RegionScope` | Creates region scope backed by linear arena bump allocator. |
| `RegionScope.AllocArray` | `r.AllocArray(size: int)` | `array` | Allocates fast arena array tied to region lifetime. |
| `RegionScope.AllocStruct` | `r.AllocStruct(tname: str)`| `struct` | Allocates fast arena struct tied to region lifetime. |
| `RegionScope.Reset` | `r.Reset()` | `bool` | Resets arena allocation bump pointer in $O(1)$ time for buffer reuse. |
| `RegionScope.AllocCount` | `r.AllocCount()` | `int` | Returns count of active objects allocated in the region arena. |
| `RegionScope.AllocatedBytes` | `r.AllocatedBytes()` | `int` | Returns total bytes consumed by the arena buffer and headers. |
| `RegionScope.Dispose` | `r.Dispose()` | `nil` | Frees entire region arena buffer in $O(1)$ time. |
| `RegionExit` | `RegionExit(r)` | `nil` | Runtime auto-cleanup dispatcher emitted at region scope exit. |
| `ArenaReset` | `ArenaReset(arena)` | `bool` | Native C stdlib: Resets arena allocations and active count to 0. |
| `ArenaAllocCount` | `ArenaAllocCount(arena)` | `int` | Native C stdlib: Queries active object count within target arena. |
| `ArenaAllocatedBytes` | `ArenaAllocatedBytes(arena)` | `int` | Native C stdlib: Queries total bytes consumed by target arena. |
| `Task.Delay` / `TaskDelay` | `Task.Delay(ms: int)` | `task` | Spawns background timer task completing after `ms` milliseconds. |
| `Task.WhenAll` / `TaskWhenAll` | `Task.WhenAll(tasks: [task])` | `[any]` | Synchronously waits for all tasks in array and returns array of results. |
| `Task.WhenAny` / `TaskWhenAny` | `Task.WhenAny(tasks: [task])` | `{index, value}` | Returns `{index, value}` of the first completed task from tasks array. |

---

## A.11 Automatic Differentiation, Physical Units & Geometric Vectors

| Function / Type | Signature | Return Type | Description |
| :--- | :--- | :--- | :--- |
| `Var` | `Var(val: float, tape_id: int = 0)` | `AutoVar` | Creates leaf autodiff variable tracked on reverse-mode tape. |
| `AutoVar` | `AutoVar` | `struct` | Autodiff node with `.val()`, `.grad()`, `.backward()`, `.Add()`, `.Sub()`, `.Mul()`, `.Div()`, `.Pow()`, `.Exp()`, `.Log()`, `.Sin()`, `.Cos()`, `.Tan()`, `.Relu()`, `.Sigmoid()`, `.Tanh()`, `.Sqrt()`. |
| `backward` | `backward(loss: AutoVar)` | `float` | Executes $O(1)$ reverse topological backpropagation sweep from loss. |
| `grad_reverse` | `grad_reverse(f: fn, ...args)` | `float \| arr` | High-level analytical gradient vector evaluator using reverse-mode tape. |
| `TapeNew` | `TapeNew()` | `int` | Allocates new isolated computational graph tape slot. |
| `TapeFree` | `TapeFree(tape_id: int)` | `nil` | Deallocates computational tape memory buffers. |
| `TapeDefault` | `TapeDefault()` | `int` | Returns default computational tape ID (0). |
| `TapeReset` | `TapeReset(tape_id: int)` | `nil` | Resets tape count to 0 without reallocating underlying buffers. |
| `TapeVar` | `TapeVar(tape_id, val)` | `int` | Low-level C built-in: allocates leaf variable node on tape. |
| `TapeOp` | `TapeOp(tape_id, op, lhs, rhs, aux)` | `int` | Low-level C built-in: allocates operator node and computes forward value. |
| `TapeGetVal` | `TapeGetVal(tape_id, nid)` | `float` | Low-level C built-in: retrieves forward evaluation value of tape node. |
| `TapeGetGrad` | `TapeGetGrad(tape_id, nid)` | `float` | Low-level C built-in: retrieves propagated adjoint gradient of tape node. |
| `TapeBackward` | `TapeBackward(tape_id, loss_nid)` | `float` | Low-level C built-in: executes reverse topological gradient sweep. |
| `Dual` | `Dual(val: float, grad: float)` | `struct` | Dual number forward-mode auto-diff wrapper with `.Add()`, `.Mul()`, `.val`, `.grad`. |
| `DualNew` | `DualNew(val: float, deriv: float)` | `struct` | Allocates dual number carrying scalar value and derivative component. |
| `DualSin` | `DualSin(d: struct)` | `struct` | Computes sine of dual number with automatic chain rule propagation ($\sin(x) + x' \cos(x) \epsilon$). |
| `grad` | `grad(f: fn, x: float)` | `float` | Computes derivative $f'(x)$ using forward-mode automatic differentiation. |
| `jvp` | `jvp(f: fn, x: float, v: float)` | `float` | Computes Jacobian-Vector Product $J_f(x) \cdot v$. |
| `MatrixNew` | `MatrixNew(rows: int, cols: int)` | `struct` | Allocates zero-initialized 2D numeric matrix with `.Get(r, c)` and `.Set(r, c, v)`. |
| `MatrixFrom`| `MatrixFrom(rows: int, cols: int, data: arr)` | `struct` | Allocates 2D matrix populated from row-major flattened array. |
| `Meter` | `Meter(mag: float)` | `struct` | Length unit with magnitude and dimensional exponent $L=1$. |
| `Second` | `Second(mag: float)` | `struct` | Time unit with magnitude and dimensional exponent $T=1$. |
| `Kilogram` | `Kilogram(mag: float)` | `struct` | Mass unit with magnitude and dimensional exponent $M=1$. |
| `Speed` | `Speed(d, t)` | `struct` | Velocity quantity ($L^1 \cdot T^{-1}$). |
| `Acceleration` | `Acceleration(v, t)` | `struct` | Acceleration quantity ($L^1 \cdot T^{-2}$). |
| `Newton` | `Newton(m, a)` | `struct` | Force quantity ($M^1 \cdot L^1 \cdot T^{-2}$). |
| `Joule` | `Joule(f, d)` | `struct` | Work / Energy quantity ($M^1 \cdot L^2 \cdot T^{-2}$). |
| `Watt` | `Watt(w, t)` | `struct` | Power quantity ($M^1 \cdot L^2 \cdot T^{-3}$). |
| `Vec2` | `Vec2(x: float, y: float)` | `struct` | 2D SIMD vector supporting component swizzles (`.yx`, `.xx`), `.Length()`, `.Normalize()`, `.Dot()`. |
| `Vec3` | `Vec3(x: float, y: float, z: float)` | `struct` | 3D SIMD vector supporting swizzles (`.zyx`, `.xy`), `.Cross()`, `.Dot()`, `.Normalize()`. |
| `Vec4` | `Vec4(x, y, z, w)` | `struct` | 4D SIMD vector supporting component swizzles (`.wzyx`, `.rgba`, `.xyz`). |

---

## A.12 Lazy Iterator Pipeline & Option / Result Ergonomics

| Function / Type | Signature | Return Type | Description |
| :--- | :--- | :--- | :--- |
| `lazy` | `lazy(arr: array)` | `Iterator` | Constructs a lazy pipeline wrapper over an array. |
| `range_iter` | `range_iter(start: int, end: int)` | `RangeIterator` | Constructs lazy range sequence iterator from start to end. |
| `range_step` | `range_step(start, end, step)` | `RangeIterator` | Constructs strided lazy range iterator. |
| `Iterator.Map` | `it.Map(fn(x) -> y)` | `Iterator` | Lazy element-wise transformation adapter. |
| `Iterator.Filter` | `it.Filter(fn(x) -> bool)` | `Iterator` | Lazy element selection predicate adapter. |
| `Iterator.Take` | `it.Take(n: int)` | `Iterator` | Yields at most $n$ items from stream. |
| `Iterator.Skip` | `it.Skip(n: int)` | `Iterator` | Skips first $n$ items from stream. |
| `Iterator.Zip` | `it.Zip(other: Iterator)` | `Iterator` | Combines two iterators into `[a, b]` pairs. |
| `Iterator.Enumerate` | `it.Enumerate()` | `Iterator` | Yields indexed pairs `[index, item]`. |
| `Iterator.StepBy` | `it.StepBy(step: int)` | `Iterator` | Strides through iterator elements by step size. |
| `Iterator.Collect` | `it.Collect()` | `array` | Materializes the lazy pipeline into a concrete array. |
| `Iterator.ForEach` | `it.ForEach(fn(x))` | `nil` | Eagerly consumes each element with a callback. |
| `Iterator.Reduce` | `it.Reduce(init, fn(acc, x))` | `any` | Folds pipeline into a single accumulator value. |
| `Iterator.Sum` | `it.Sum()` | `int \| float` | Computes arithmetic sum of all elements. |
| `Iterator.Count` | `it.Count()` | `int` | Counts total elements in stream. |
| `Iterator.Any` | `it.Any(predicate)` | `bool` | Returns true if any element satisfies predicate (short-circuits). |
| `Iterator.All` | `it.All(predicate)` | `bool` | Returns true if all elements satisfy predicate (short-circuits). |
| `Iterator.First` | `it.First()` | `Option` | Returns `Some(first)` or `None` if stream is empty. |
| `Iterator.Find` | `it.Find(predicate)` | `Option` | Returns `Some(elem)` matching predicate or `None`. |
| `Some` | `Some(val: any)` | `Option` | Constructs `Option.Some(val)` instance. |
| `None` | `None` | `Option` | Bare identifier evaluating to `Option.None`. |
| `Option.IsSome` | `opt.IsSome()` | `bool` | Returns true if variant is `Some`. |
| `Option.IsNone` | `opt.IsNone()` | `bool` | Returns true if variant is `None`. |
| `Option.Unwrap` | `opt.Unwrap()` | `any` | Unwraps payload value, panicking if `None`. |
| `Option.UnwrapOr` | `opt.UnwrapOr(default)` | `any` | Unwraps value or returns fallback if `None`. |
| `Option.Expect` | `opt.Expect(msg: str)` | `any` | Unwraps value, panicking with custom message if `None`. |
| `Ok` | `Ok(val: any)` | `Result` | Constructs `Result.Ok(val)` instance. |
| `Err` | `Err(err: any)` | `Result` | Constructs `Result.Err(err)` instance. |
| `Result.IsOk` | `res.IsOk()` | `bool` | Returns true if variant is `Ok`. |
| `Result.IsErr` | `res.IsErr()` | `bool` | Returns true if variant is `Err`. |
| `Result.Unwrap` | `res.Unwrap()` | `any` | Unwraps value, panicking with error message if `Err`. |
| `Result.UnwrapOr` | `res.UnwrapOr(default)` | `any` | Unwraps value or returns fallback if `Err`. |
| `Result.Expect` | `res.Expect(msg: str)` | `any` | Unwraps value, panicking with custom error prefix if `Err`. |
| `Result.MapErr` | `res.MapErr(fn(e))` | `Result` | Maps error payload through transform function if `Err`. |

---

## A.13 Systems Programming, Numeric Primitives & Introspection

| Function / Keyword | Signature | Return Type | Description |
| :--- | :--- | :--- | :--- |
| `unsafe` | `unsafe { ... }` | `any` | Bypasses borrow checker rules for low-level memory and raw FFI operations. |
| `SizeOf` | `SizeOf(typename: str)` | `int` | Returns byte size of struct type matching target C ABI. |
| `AlignOf` | `AlignOf(typename: str)` | `int` | Returns memory alignment requirement in bytes. |
| `OffsetOf` | `OffsetOf(typename, field)` | `int` | Returns byte offset of struct field. |
| `IsSend` | `IsSend(val: any)` | `bool` | Concurrency check: verifies value has no unshared cross-task references. |
| `IsSync` | `IsSync(val: any)` | `bool` | Concurrency check: verifies value can be safely referenced concurrently. |
| `starts_with` / `StartsWith` | `starts_with(str, prefix)` | `bool` | Checks if string begins with specified prefix. |
| `ends_with` / `EndsWith` | `ends_with(str, suffix)` | `bool` | Checks if string terminates with specified suffix. |
| `contains` / `Contains` | `contains(str, substr)` | `bool` | Checks if substring exists in source string. |
| `array_contains` | `array_contains(arr, val)` | `bool` | Checks if value exists in array. |
| `abs` | `abs(x: num)` | `num` | Absolute value of integer or float. |
| `min` | `min(a: num, b: num)` | `num` | Minimum of two numbers. |
| `clamp` | `clamp(val, low, high)` | `num` | Clamps numeric value to inclusive $[low, high]$ bounds. |

---

## A.14 Modern Language Ergonomics & Tooling

| Feature / Syntax | Example | Description |
| :--- | :--- | :--- |
| **Top-Level `const`** | `const MAX_RETRIES = 5;` | Module-level immutable constant, accessible across all functions, inlined at compile time with zero runtime overhead. |
| **Namespace Operator (`::`)** | `Math::Clamp(val, 0, 10)` | Resolves static functions and namespaced methods across types and modules (`Type::Method(...)`). |
| **Error Propagation (`?`)** | `let val = result?;` | Postfix unwrapping operator for `Result` and `Option`; unwraps `Ok`/`Some` or early-returns `Err`/`None`. |
| **Pattern Matching (`match`)** | `match (val) { case 1 => { ... } default => { ... } }` | Native branching over scalar values, strings, and enum discriminants with clean syntax. |
| **HTML Doc Generator** | `aks doc source.aks output.html` | Generates a dark-mode styled HTML documentation page for functions, structs, enums, and constants. |

---

## A.15 Verification, Synthesis, Cryptography, DST & Distributed Runtime Builtins

| Function | Signature | Return Type | Description |
| :--- | :--- | :--- | :--- |
| `TelescopeRun` | `TelescopeRun(src: str, fn: str, arg: int)` | `array` | Runs closed-form polynomial/XOR loop telescoping on MIR and returns $O(1)$ evaluation stats. |
| `PccCertify` / `PccVerifyFile` | `PccCertify(src: str, out: str)` | `array` / `bool` | Emits and independently verifies Ed25519-signed `AKSPCC01` Proof-Carrying Code MIR certificates. |
| `CtVerify` / `CtHarden` | `CtVerify(src: str, mask: int)` | `array` | Audits secret-tainted branches/divisions (`CtVerify`) and lowers branches to masks (`CtHarden`). |
| `HybridInverseSolve` | `HybridInverseSolve(src: str, fn: str, target: float, ...)` | `array` | Solves degree-1/2 MIR inverse targets analytically in `0` iterations or falls back to CFG adjoint. |
| `ReverseBlame` | `ReverseBlame(src: str, fn: str, ...)` | `array` | Ranks input parameter and capsule-event sensitivity deltas on MIR CFGs. |
| `LiquidDispatch` / `WattSchedule` | `LiquidDispatch(...)` / `WattSchedule(...)` | `array` | Adaptive Scalar-to-AutoPar execution handoff and Energy-Delay Product (`Watts * Time^2`) scheduling. |
| `GpuDispatch` | `GpuDispatch(src: str, fn: str, buf: array)` | `array` | Compiles MIR kernel to SPIR-V and executes via Vulkan compute pipeline. |
| `PolicyCreate` / `PolicyRead` | `PolicyCreate(data, auth, max_reads)` | `array` | Manages `AKSPOL01` burn-after-$N$-read authenticated data capsules with tamper shredding. |
| `MediaSign` / `MediaRedact` / `MediaVerify` | `MediaSign(buf, priv)` | `array` | Generates `AKSPRV01` buffer provenance seals and verifies authorized sub-region redactions. |
| `CapDrop` / `CapMintLease` / `CapEvalIsolated` | `CapEvalIsolated(src, mask, req_proof)` | `array` | Enforces Zero-Trust MIR safety gates, signed capability leases, and least-privilege sub-VMs. |
| `FheKeygen` / `FheEncrypt` / `FheAdd` / `FheMul` / `FheDecrypt` | `FheMul(fhe, c1, c2)` | `int` / `bool` | Negacyclic Ring-LWE BFV encrypted arithmetic and dot-product operations. |
| `ZkPqRegister` / `ZkPqChallenge` / `ZkPqCreateProof` / `ZkPqVerifyProof` | `ZkPqVerifyProof(proof)` | `array` | RLWE-256 + origin-bound Fiat-Shamir Ed25519 single-use zero-knowledge authentication. |
| `AssetConservationVerify` / `LedgerVerifyTxFlow` | `AssetConservationVerify(src)` | `array` | Verifies static linear asset conservation (0 double-spend/leak) and Blake2b double-entry ledgers. |
| `CrdtNew` / `CrdtCounterAdd` / `CrdtSetAdd` / `CrdtMapPut` / `CrdtMerge` / `CrdtStateHash` | `CrdtMerge(dst, src)` | `int` / `bool` / `str` | Conflict-free replicated data types with order-independent Blake2b roots and `AKSCRT01` sync. |
| `BridgeTransform` | `BridgeTransform(src_schema, dst_schema, vals)` | `array` | Synthesizes unit-converting schema bridges (`cents->usd`, `ms->s`) with dimension checking. |
| `CausalDiagnosePatch` | `CausalDiagnosePatch(src, fn, pass, fail, safe)` | `array` | Isolates failing trace diffs and synthesizes PCC-certified MIR hot-patch guards. |
| `DstSweepChaos` / `DstReplaySeed` / `DstRandFloat` / `DstClockNs` / `DstPacketDeliver` | `DstSweepChaos(src, seed, trials, pct)` | `array` | Deterministic Simulation Testing chaos sweep, virtual clock/PRNG control, and exact seed replay. |
| `TeleportCheckpoint` / `TeleportRunAndMigrate` | `TeleportRunAndMigrate(host, port, src)` | `array` | Freezes mid-function VM frame/PC/stack into Ed25519 `AKSTEL01` bundle and resumes on TCP worker. |
| `SecretVerifyProgram` / `SecretBind` / `SecretVerifyEqual` / `SecretHash` / `SecretDestroy` | `SecretVerifyProgram(src)` | `array` / `int` / `bool` | Static AST taint leak verifier and CSPRNG XOR-reblinded encrypted-RAM secret vault. |
| `SynthCegisFn` | `SynthCegisFn(examples, inv_mask, depth)` | `array` | Bottom-up observational-equivalence CEGIS synthesizer emitting PCC-certified MIR. |
| `WcetVerifyFn` | `WcetVerifyFn(src, fn, budget_ops)` | `array` | Static `@realtime` WCET verifier checking zero allocation, acyclic call graph, bounded loops, and op budget. |

---

## A.16 ZK-VM Proving, Time-Travel, Choreographies, DBSP, Differential Privacy, Epochs & Hot Upgrade (`stdlib_frontier_next.c`)

| Function | Signature | Return Type | Description |
| :--- | :--- | :--- | :--- |
| `ZkProveExec` / `ZkProveCall` | `ZkProveCall(fn: fn, args: array)` | `array` | Captures live Goldilocks $\mathbb{F}_p$ VM trace + Blake2b Merkle AIR proof (`AKSZK01`) and verifies output. |
| `ZkVerifyExec` / `ZkVerifyTamperReject` / `ZkFreeProof` | `ZkVerifyExec(handle: int)` | `bool` | Constant-check proof verifier, 3-mode tamper detector, and handle cleanup. |
| `TimeTravelRun` / `TimeTravelRewind` / `TimeTravelStepBack` | `TimeTravelRun(src: str)` | `array` / `bool` / `int` | Records step deltas/snapshots and rewinds or steps backwards through VM execution history. |
| `TimeTravelGetVar` / `TimeTravelWhoChanged` / `TimeTravelFork` / `TimeTravelFree` | `TimeTravelFork(h: int, step: int, var: str, val: int)` | `array` / `int` / `bool` | Queries variable timeline watchpoints and forks live execution with overridden state. |
| `ChoreoVerifyAndRun` | `ChoreoVerifyAndRun(dsl: str, branch: str)` | `array` | Verifies Knowledge-of-Choice + deadlock freedom via EPP and executes typestate state machines. |
| `DbspJoinNew` / `DbspJoinStep` / `DbspJoinFree` | `DbspJoinStep(h: int, dA: array, dB: array, check: bool)` | `int` / `array` / `bool` | Maintains algebraic $\mathbb{Z}$-set bilinear $O(|\Delta|)$ equi-join with positive/negative retractions and full-scan parity checks. |
| `DpAnalyzeCode` / `DpBudgetNew` / `DpRelease` / `DpBudgetFree` | `DpRelease(lg: int, val: float, sens: float, eps: float)` | `array` / `int` / `bool` | Enforces $(\varepsilon, \delta)$ sensitivity bounds, Blake2b budget ledgers, and CSPRNG Laplace noise release. |
| `EpochVerifyCode` / `EpochCreate` / `EpochStore` / `EpochRead` / `EpochObliterate` | `EpochObliterate(h: int)` | `array` / `int` / `str` | Encrypts tenant secrets per epoch, wipes the root key in $O(1)$, and signs Ed25519 `AKSEPH01` erasure receipts. |
| `HotUpgradeSimulate` | `HotUpgradeSimulate(v1: str, v2: str, global: str, probe_fn: str, inject_fail: bool)` | `array` | Performs MIR safety-gated V1->V2 swap, canonical struct state-lens migration, and auto-rollback on probe failure. |



