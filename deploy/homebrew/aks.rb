class Aks < Formula
  desc "Systems and application programming language with a unified native toolchain"
  homepage "https://github.com/aks-lang/aks-lang"
  url "https://github.com/aks-lang/aks-lang/archive/refs/tags/v1.3.1.tar.gz"
  sha256 "467770240f0fb266b4822ea2f164e4bbaa78c3a626c09038eb3332f9ab5da2ac"
  license "MIT"
  head "https://github.com/aks-lang/aks-lang.git", branch: "main"

  on_linux do
    depends_on "liburing" => :recommended
  end

  def install
    ENV["CC"] = ENV.cc
    system "bash", "build.sh"
    bin.install "build/aks"
    bin.install "build/aksls" if File.exist?("build/aksls")
    bin.install "build/aksfmt" if File.exist?("build/aksfmt")
    bin.install "build/akslint" if File.exist?("build/akslint")
    lib.install "build/libaks.dylib" if OS.mac? && File.exist?("build/libaks.dylib")
    lib.install "build/libaks.so" if OS.linux? && File.exist?("build/libaks.so")
    (include/"aks").install Dir["include/*.h"]
  end

  test do
    assert_match version.to_s, shell_output("#{bin}/aks --version")
    (testpath/"hello.aks").write('print("ok");')
    assert_match "ok", shell_output("#{bin}/aks run #{testpath}/hello.aks")
  end
end
