# 命令行工具

`palmprint_quality_check.exe [--mirrored] image ...` 按传入顺序显示每张图片的编号和检测结果，不保存模板。正常完成时返回 0，包括成功拒绝不合格样本。样本读取或推理出错返回 1，参数、配置或模型出错返回 2。公开样图的自动断言见 scripts/check-samples.ps1。

`palmprint_evaluate.exe --input input.json --json-output result.json --csv-output result.csv` 使用标注好的分数进行统计。随附的 synthetic_evaluation_fixture_v0.10.0.json 仅验证指标计算流程。它不提供真实人群准确率。
