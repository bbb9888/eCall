param(
    [string]$Python = "python",
    [string]$Protoc
)

$ErrorActionPreference = "Stop"
$SomeIpRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$WorkspaceRoot = (Resolve-Path (Join-Path $SomeIpRoot "../..")).Path
$GeneratorRoot = Join-Path $WorkspaceRoot "codegen-fixed/vsomeip-codegenerator"

if (-not $Protoc) {
    $Protoc = Join-Path $WorkspaceRoot "third_party/protoc-3.19.6-win64/bin/protoc.exe"
}
if (-not (Test-Path -LiteralPath $Protoc)) {
    throw "protoc 3.19.6 not found: $Protoc"
}

$env:PYTHONUTF8 = "1"
Push-Location $GeneratorRoot
try {
    & $Python -c "from someip_gen.cli import main; main()" `
        --fidl (Join-Path $SomeIpRoot "interfaces/ecall.fidl") `
        --proto (Join-Path $SomeIpRoot "interfaces/ecall.proto") `
        --output (Join-Path $SomeIpRoot "generated") `
        --target both `
        --cmake `
        --no-generic `
        --protoc $Protoc `
        --default-timeout 3000 `
        --max-payload-size 4096
    if ($LASTEXITCODE -ne 0) {
        throw "someip-gen failed with exit code $LASTEXITCODE"
    }

    # --no-generic does not emit these files; remove artifacts left by an
    # earlier generic-enabled generation so they cannot be compiled by mistake.
    $StaleGenericArtifacts = @(
        (Join-Path $SomeIpRoot "generated/generic/generic.fidl"),
        (Join-Path $SomeIpRoot "generated/generic/ecall_generic.proto"),
        (Join-Path $SomeIpRoot "generated/proto/ecall_generic.pb.cc"),
        (Join-Path $SomeIpRoot "generated/proto/ecall_generic.pb.h")
    )
    foreach ($Artifact in $StaleGenericArtifacts) {
        if (Test-Path -LiteralPath $Artifact -PathType Leaf) {
            Remove-Item -LiteralPath $Artifact -Force
        }
    }
    $GenericOutputDir = Join-Path $SomeIpRoot "generated/generic"
    if ((Test-Path -LiteralPath $GenericOutputDir -PathType Container) -and
        -not (Get-ChildItem -LiteralPath $GenericOutputDir -Force)) {
        Remove-Item -LiteralPath $GenericOutputDir
    }
}
finally {
    Pop-Location
}
