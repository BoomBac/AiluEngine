# M2 分析

前置：M1 通过。优先构建运行微软 TopHeaders、BottleneckCompileFinder、RecursiveTemplateInspector 等。补充轻量工具将 TU、头文件 inclusive/exclusive、include parent chains、template、project/tasks、phase intervals 输出 JSON/CSV。核对 PCH 和公共头影响范围，读实际源码定位根因。

Acceptance：统计时间单位与去重方法明确；墙钟/工作量/关键路径不混淆；top30 有程序化数据和源码位置；缺失/噪声有边界说明。

Outcome：通过。官方5个样例与SDK全量导出、binlog重放、898 TU跟踪闭包分析完成。官方TopHeaders30项一致；include父关联完整。模板静态位置索引见报告4.3，未伪造SDK不提供的行号。
