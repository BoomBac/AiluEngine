# M1 implementation

八项工作包见README。移出定义应保持签名、noexcept、默认参数、函数体数据流与所有权；抽薄头不改变序列化字段/反射身份。
需要不完整类型的unique_ptr析构和按值完整类型依赖在正确CPP处定义。对移除传递include的直接消费者补齐其实际需要的头。

Acceptance：所有P1/P2有代码；直接/独立consumer接线和宏配置静态核对；无手工generated改动；没有执行编译/配置/运行。

Outcome：通过本轮静态实施门。八项已落地，用户“不编译”约束保持；详见progress与性能笔记。不代表编译/运行验收通过。
