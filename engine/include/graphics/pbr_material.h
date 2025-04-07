// engine/include/graphics/pbr_material.h
#pragma once
#include "material.h"

class PBRMaterial : public Material {
public:
    PBRMaterial();

    void setAlbedo(const glm::vec3& albedo);
    void setMetallic(float metallic);
    void setRoughness(float roughness);
    void setAO(float ao);

    void bind(Shader& shader) override;

private:
    glm::vec3 m_albedo;
    float m_metallic;
    float m_roughness;
    float m_ao;
};
