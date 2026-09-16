#version 330 core
in vec2 vUV;

out vec4 FragColor;

void main() {
    // Simple procedural color from UV so the demo needs no texture asset.
    FragColor = vec4(0.2 + 0.6 * vUV.x, 0.3 + 0.4 * vUV.y, 0.45, 1.0);
}
