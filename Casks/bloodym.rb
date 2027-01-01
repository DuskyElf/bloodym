cask "bloodym" do
  version "1.2.1"
  sha256 "2c8f23dd629fdd9470b5f0cb9f5491b89995ed782491b933b3c931b43ac568ef"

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
