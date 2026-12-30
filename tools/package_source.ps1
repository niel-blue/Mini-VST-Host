param([string]$OutputName = 'MiniVstHost-source.zip')
$ErrorActionPreference = 'Stop'
$project = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if([IO.Path]::GetFileName($OutputName) -ne $OutputName -or ! $OutputName.EndsWith('.zip')) {
  throw 'OutputName must be a zip filename.'
}
if(!(Test-Path -LiteralPath (Join-Path $project 'LICENSE'))) {
  throw 'Confirm the project license before packaging.'
}
$items = @('src','tests','assets','docs/development.md','docs/vst2-compatibility.md',
  'licenses','tools','CMakeLists.txt',
  'app_resources.rc','README.md','README_EN.md','THIRD_PARTY_NOTICES.md',
  'LICENSE','.gitignore','.gitattributes')
$paths = $items | ForEach-Object { Join-Path $project $_ }
$unexpected = Get-ChildItem -LiteralPath $paths -Recurse -File |
  Where-Object { $_.Extension -in @('.cfg','.state','.exe','.dll','.pdb','.obj') }
if($unexpected) { throw 'Source package contains runtime/generated files.' }
$destination = Join-Path $project 'dist'
New-Item -ItemType Directory -Force -Path $destination | Out-Null
$stage = Join-Path $destination ('.source-stage-' + [guid]::NewGuid().ToString('N'))
$stageRoot = [IO.Path]::GetFullPath($stage).TrimEnd('\') + '\'
$distRoot = [IO.Path]::GetFullPath($destination).TrimEnd('\') + '\'
if(!$stageRoot.StartsWith($distRoot, [StringComparison]::OrdinalIgnoreCase)) {
  throw 'Temporary package path is outside dist.'
}
New-Item -ItemType Directory -Path $stage | Out-Null
try {
  foreach($item in $items) {
    $source = Join-Path $project $item
    $target = Join-Path $stage $item
    if(Test-Path -LiteralPath $source -PathType Container) {
      New-Item -ItemType Directory -Force -Path $target | Out-Null
      Get-ChildItem -LiteralPath $source -Force | Copy-Item -Destination $target -Recurse -Force
    } else {
      New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
      Copy-Item -LiteralPath $source -Destination $target -Force
    }
  }
  Compress-Archive -Path (Join-Path $stage '*') -DestinationPath (Join-Path $destination $OutputName) -Force
} finally {
  $resolvedStage = [IO.Path]::GetFullPath($stage).TrimEnd('\') + '\'
  if($resolvedStage.StartsWith($distRoot, [StringComparison]::OrdinalIgnoreCase)) {
    Remove-Item -LiteralPath $stage -Recurse -Force
  }
}
Write-Output (Join-Path $destination $OutputName)
