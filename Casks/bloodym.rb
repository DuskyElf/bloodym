cask "bloodym" do
  version "1.1.0"
  sha256 "e803b4569c363633aa6bc112a979e9ef93caadda987f142a490c9382a5b45c32"

  url "https://github.com/gusquadri/bloodym/releases/download/v#{version}/Bloodym.dmg"
  name "Bloodym"
  desc "YouTube Music player without the browser"
  homepage "https://github.com/gusquadri/bloodym"

  livecheck do
    url :url
    strategy :github_latest
  end

  auto_updates true
  depends_on arch: :arm64
  depends_on macos: :sequoia

  app "Bloodym.app"

  zap trash: [
    "~/.config/bloodym",
    "~/Library/Caches/bloodym",
  ]
end
