# Windows x64 发布流程

## 版本与预检

采用 `v主版本.次版本.补丁` 标签。补丁用于兼容修复，次版本用于新功能，破坏数据或操作兼容性时先写迁移与回退说明。实验构建不标成稳定版。已发布的标签和附件不覆盖；有问题发布新版本。

1. 发布 PR 只需更新 `xmake.lua` 的 `set_version` 和 `CHANGELOG.md` 的版本节。xmake 从 `set_version` 生成文件与产品的版本资源：字符串为 `X.Y.Z`，数字为 `X,Y,Z,0`。资源管理器的「文件版本」可能显示四段 `X.Y.Z.0`，「产品版本」为 `X.Y.Z`，文件描述应为 `mlaunch`。将「未发布」内容归档，注明日期、升级步骤、兼容性与限制。检查许可证和第三方声明。
2. 按 [CONTRIBUTING.md](../CONTRIBUTING.md) 全新构建。用 `pwsh -File tools/package_release.ps1` 预检本地包。脚本只打包 x64 Release EXE、README、变更日志、许可与第三方声明，不递归收集工作区文件。
3. 合入 `main`，在 [Actions](https://github.com/luiox/mlaunch/actions/workflows/build.yml) 选取对应的 **push / main** 构建，确认 Debug、Release 和测试均成功。只发布该次 CI 的 Release 附件，不重编、不使用 PR 或调试产物。CI 只读，不能自行发布。

## 从已验证的 CI 产物创建草稿

在干净的 `main` 上使用 PowerShell 7 和 GitHub CLI。输入本次发布版本与运行 ID。每次用新的空目录下载；失败时先查明原因，不覆盖旧附件。

```powershell
$ErrorActionPreference = 'Stop'
$repo = 'luiox/mlaunch'
$tag = Read-Host '版本标签（格式 vX.Y.Z）'
if ($tag -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+$') { throw '版本标签格式错误' }
$run = Read-Host 'main push 的 Actions run ID'
$sha = git rev-parse HEAD
$ci = gh run view $run -R $repo --json event,headSha,headBranch,conclusion,workflowName | ConvertFrom-Json
if (!$ci -or $ci.workflowName -ne 'build' -or $ci.event -ne 'push' -or $ci.headBranch -ne 'main' -or $ci.headSha -ne $sha -or $ci.conclusion -ne 'success') { throw 'CI 与发布提交不匹配' }
$dir = New-Item -ItemType Directory -Path "dist/review-$run"
gh run download $run -R $repo -n mlaunch-windows-x64-release -D $dir.FullName
if ($LASTEXITCODE) { throw '下载失败' }
$zip = Join-Path $dir.FullName "mlaunch-$tag-windows-x64.zip"
$notes = Join-Path $dir.FullName 'release-notes.md'
$actual = (Get-FileHash $zip -Algorithm SHA256).Hash
if ((Get-Content "$zip.sha256" -Raw).Trim() -ne "$actual  $(Split-Path $zip -Leaf)") { throw '校验失败' }
Expand-Archive -LiteralPath $zip -DestinationPath "$dir/unpacked"
Get-ChildItem "$dir/unpacked"
Get-Content $notes
```

核对清单、版本、发布说明和 SHA-256。使用隔离账户或虚拟机验证解压启动、设置、退出和旧版导入；记录未覆盖条件。确认标签不存在且发布目标 SHA 无误后：

```powershell
git tag -a $tag $sha -m "mlaunch $tag"
if ($LASTEXITCODE) { throw '创建标签失败' }
git push origin "refs/tags/$tag"
if ($LASTEXITCODE) { throw '推送标签失败' }
gh release create $tag -R $repo --verify-tag --draft --title "mlaunch $tag" --notes-file $notes $zip "$zip.sha256"
```

在 GitHub 草稿页核对目标标签、两份附件及说明后手动发布。确认 Releases 最新版本可下载，下载 ZIP 复算 SHA-256。若上传失败，先核对现有标签仍指向同一提交，再补传草稿，不要强推或重打标签。
