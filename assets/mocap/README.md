# Webcam hand tracking models

- `palm_detection_lite.onnx` and `hand_landmark_lite.onnx` are Google's MediaPipe Hands
  models (`palm_detection_lite.tflite`, `hand_landmark_lite.tflite` from
  storage.googleapis.com/mediapipe-assets), converted to ONNX with tf2onnx (opset 13).
  They are licensed under the Apache License 2.0 by Google.
- They are embedded in parallax-host.exe (resources.rc) and run by ONNX Runtime
  (onnxruntime.dll, shipped next to the exe; see third_party/onnxruntime).

To regenerate:

    pip install tensorflow-cpu tf2onnx
    python -m tf2onnx.convert --tflite palm_detection_lite.tflite --output palm_detection_lite.onnx --opset 13
    python -m tf2onnx.convert --tflite hand_landmark_lite.tflite --output hand_landmark_lite.onnx --opset 13
