# PowerShell build script for media-proofs.
# Windows is not supported yet: the media bridges link system FFmpeg/miniaudio
# and are verified on macOS arm64 / Linux.
Write-Error "media-proofs does not build on Windows yet."
exit 1
