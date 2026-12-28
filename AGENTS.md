# Dittosd 项目协作与推送规范

## 远程仓库与分支
- 远程仓库：`origin`（`https://github.com/yefire8411/Dittosd.git`）
- 主分支：`master`

## 提交与发版推送流程
当用户要求提交并推送（或发版）本项目改动时，默认按以下流程执行，无需每次重复确认细节：

1. **检查改动与暂存**
   - 运行 `git status` 确认修改文件，避免误提交临时或无关文件。
   - 暂存本次需要提交的文件。

2. **提交代码**
   - 提交信息使用 Conventional Commits 风格，**必须同时包含中英文双语说明**（格式如 `feat: 中文说明 / English summary`、`fix: 中文说明 / English summary`、`docs: ...`、`ci: ...`）。
   - 注意：GitHub Actions（`.github/workflows/release-dittosd.yml`）会自动提取上一个 `v*` 标签至 `HEAD` 的 commit 标题生成 Release Changelog，因此每条 commit 标题都必须默认带中英文，确保发布的更新日志同时呈现中英文内容。

3. **递增版本号并打轻量标签（发版推送）**
   - 查询当前最新标签：
     ```powershell
     git tag --sort=-v:refname | Select-Object -First 5
     ```
   - 标签格式为 `v3.25.<N>`（lightweight tag，例如 `v3.25.15` → `v3.25.16`）。
   - 创建下一个递增版本标签：
     ```powershell
     git tag v3.25.<N+1>
     ```

4. **推送分支与标签**
   - 一次推送 `master` 分支和新建标签：
     ```powershell
     git push origin master v3.25.<N+1>
     ```
   - 推送 `v*` 标签后会自动触发 `.github/workflows/release-dittosd.yml`（在 GitHub Actions 中自动完成 NuGet 包还原、Release x64 编译、便携版 ZIP / Inno Setup 安装包打包以及 GitHub Release 发布）。
   - 若用户明确说明本次仅推送代码、不发布新版本，则只推送 `git push origin master`，不创建 `v*` 标签。

## 编译说明
- 本地工作区默认不包含 NuGet 还原后的 `packages/` 目录（`zlib-msvc` / `libpng-msvc`）；完整构建与打包依赖 GitHub Actions 工作流完成。
