cask "bloodym" do
  version "1.2.2"
  sha256 "cffae105ada1a2201340c863da8499a5e5c8977ffd380fa63383e547043556d2"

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
