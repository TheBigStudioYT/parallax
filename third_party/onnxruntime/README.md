# ONNX Runtime 1.20.1 (MIT, Microsoft)

Only the C API header is vendored here. onnxruntime.dll comes from the
Microsoft.ML.OnnxRuntime 1.20.1 NuGet package (runtimes/win-x64/native) and ships next to
parallax-host.exe; Parallax loads it at run time (host/src/mocap.cpp).
