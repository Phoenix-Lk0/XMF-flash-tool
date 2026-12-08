# MountX

把当前脚本所在的 U 盘卷挂载为 `X:`。

## 用法

1. 把整个 `MountX` 文件夹复制到 U 盘根目录
2. 双击 `MountX.cmd`
3. UAC 弹窗选择“是”
4. 脚本会把 U 盘当前盘符改成 `X:`

成功后可以关闭窗口。

如果直接运行 `MountX.ps1`，脚本也会自己申请管理员权限。  
但更推荐双击 `MountX.cmd`，避免 PowerShell 执行策略拦截。

## 规则

- 只改**脚本所在的那个卷**，不依赖卷标或固定盘符
- 如果当前已经是 `X:`，直接退出
- 如果 `X:` 已被别的盘占用，脚本会报错并停止
- 只在这台电脑生效；换电脑后重新运行即可
- 盘符修改会写入 Windows 挂载管理器，重启后仍保留

## 要求

- Windows 8 / Server 2012 或更新版本
- 管理员权限
- U 盘不是只读/写保护状态

## 常见问题

### 双击后没有反应

用管理员 PowerShell 运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\MountX.ps1
```

### 提示 X 盘被占用

先到“磁盘管理”释放 X 盘，或确认没有光驱/网络盘占用 X。

### 换电脑后盘符又变了

这是 Windows 的正常行为。每台新电脑运行一次 `MountX.cmd` 即可。
