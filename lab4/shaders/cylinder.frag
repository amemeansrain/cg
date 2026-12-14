#version 450
// Фрагментный шейдер: складываем освещение по модели Блинна-Фонга.

layout(location = 0) in vec3 worldPosition;
layout(location = 1) in vec3 worldNormal;
layout(location = 2) in vec2 uv;
layout(location = 0) out vec4 outColor;

// UBO сцены: камера, ambient, направленный свет и числа источников.
layout(set = 0, binding = 0, std140) uniform SceneData {
    mat4 viewProjection;
    vec4 cameraPosition;
    vec4 ambient;
    vec4 directionalDirection;
    vec4 directionalColorIntensity;
    uvec4 lightCounts;
} scene;
struct PointLight { vec4 position; vec4 colorIntensity; };
struct SpotLight { vec4 position; vec4 directionInner; vec4 colorIntensity; vec4 outer; };
// Unsized arrays: light counts and allocations are controlled by the application.
// SSBO содержат изменяемые массивы точек и прожекторов.
layout(set = 0, binding = 1, std430) readonly buffer PointLights { PointLight points[]; };
layout(set = 0, binding = 2, std430) readonly buffer SpotLights { SpotLight spots[]; };
layout(set = 0, binding = 3, std140) uniform ShadowData {
    mat4 lightViewProjection[2];
    vec4 parameters;
    uvec4 options;
} shadow;
layout(set = 0, binding = 4) uniform sampler2DShadow directionalShadowMap;
layout(set = 0, binding = 5) uniform sampler2DShadow spotShadowMap;
// Динамический UBO модели содержит матрицу, цвет блика и shininess.
layout(set = 1, binding = 0, std140) uniform ModelData {
    mat4 model;
    vec4 specularShininess;
} object;
layout(set = 1, binding = 1) uniform sampler2D albedoMap;
layout(set = 1, binding = 2) uniform sampler2D specularMap;
layout(set = 1, binding = 3) uniform sampler2D emissiveMap;
layout(push_constant) uniform SamplingEffect {
    vec4 frameRegion;
    float timeSeconds;
    uint enabled;
    uint usesAtlas;
} effect;

vec3 sampleFrame(vec2 coordinates) {
    if (effect.usesAtlas != 0u) {
        // Два повтора по окружности уменьшают растяжение портретного GIF на боку.
        if (abs(worldNormal.y) < 0.5) coordinates.x = fract(2.0 * coordinates.x + 0.5);
        coordinates = clamp(coordinates, 0.0, 1.0);
        coordinates = effect.frameRegion.xy + coordinates * effect.frameRegion.zw;
    }
    return texture(albedoMap, coordinates).rgb;
}

// Две выборки из альбедо движутся с разными смещениями по одной волне.
vec3 sampleAlbedo(out vec2 surfaceUv) {
    surfaceUv = uv;
    if (effect.enabled == 0u) return sampleFrame(uv);

    const float tau = 6.28318530718;
    float phase = tau * (3.0 * uv.x + 1.5 * uv.y) - 2.4 * effect.timeSeconds;
    vec2 wave = vec2(sin(phase), cos(phase + tau * uv.y));
    surfaceUv += vec2(0.018, 0.022) * wave;
    vec2 secondUv = uv - vec2(0.028, 0.018) * wave + vec2(0.017, 0.008);
    vec3 first = sampleFrame(surfaceUv);
    vec3 second = sampleFrame(secondUv);
    float pulse = 0.5 + 0.5 * sin(phase - 0.8);
    vec3 modulation = mix(vec3(0.74, 0.87, 1.10), vec3(1.20, 1.04, 0.89), pulse);
    return mix(first, second, 0.18 + 0.24 * pulse) * modulation;
}

// Защищаем нормализацию от деления на ноль.
vec3 safeNormalize(vec3 v) { return v * inversesqrt(max(dot(v, v), 1e-12)); }

float lightVisibility(sampler2DShadow shadowMap, mat4 lightViewProjection) {
    vec4 clip = lightViewProjection * vec4(worldPosition, 1.0);
    if (clip.w <= 0.0) return 1.0;

    // Глубина после деления на w уже находится в диапазоне [0, 1].
    vec3 projected = clip.xyz / clip.w;
    vec2 coordinates = projected.xy * 0.5 + 0.5;
    if (projected.z < 0.0 || projected.z >= 1.0 ||
        any(lessThan(coordinates, vec2(0.0))) ||
        any(greaterThanEqual(coordinates, vec2(1.0)))) return 1.0;

    // Сэмплер возвращает 1, если опорная глубина ближе к свету, чем запись в карте.
    float referenceDepth = projected.z - shadow.parameters.x;
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
    float visibility = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 sampleUv = coordinates + vec2(x, y) * texelSize;
            visibility += textureLod(shadowMap, vec3(sampleUv, referenceDepth), 0.0);
        }
    }
    return visibility / 9.0;
}

// N — нормаль, V — к камере, L — к свету; считаем рассеянный свет и блик.
vec3 blinnPhong(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 albedo, vec3 specularColor) {
    float diffuse = max(dot(N, L), 0.0);
    if (diffuse <= 0.0) return vec3(0.0); // No highlights from behind the surface.
    // Блик зависит от полувектора между направлением к свету и к камере.
    vec3 H = safeNormalize(L + V);
    float specular = pow(max(dot(N, H), 0.0), max(object.specularShininess.w, 1.0));
    return radiance * (albedo * diffuse + specularColor * specular);
}

void main() {
    vec3 N = safeNormalize(worldNormal);
    vec3 V = safeNormalize(scene.cameraPosition.xyz - worldPosition);
    vec2 surfaceUv;
    vec3 albedo = sampleAlbedo(surfaceUv);
    vec3 specularColor = object.specularShininess.rgb * texture(specularMap, surfaceUv).r;
    // Начинаем с фонового света ambient.
    vec3 color = scene.ambient.rgb * scene.ambient.w * albedo;
    // Добавляем направленный свет; направление к источнику противоположно лучам.
    float sunVisibility = 1.0;
    if (shadow.options.x != 0u && scene.directionalColorIntensity.w > 0.0)
        sunVisibility = lightVisibility(directionalShadowMap, shadow.lightViewProjection[0]);
    color += sunVisibility * blinnPhong(N, V, safeNormalize(-scene.directionalDirection.xyz),
                                       scene.directionalColorIntensity.rgb * scene.directionalColorIntensity.w,
                                       albedo, specularColor);
    // Добавляем точки: яркость уменьшается как 1 / расстояние в квадрате.
    for (uint i = 0; i < scene.lightCounts.x; ++i) {
        vec3 delta = points[i].position.xyz - worldPosition;
        float distanceSquared = max(dot(delta, delta), 0.01);
        vec3 radiance = points[i].colorIntensity.rgb * points[i].colorIntensity.w / distanceSquared;
        color += blinnPhong(N, V, safeNormalize(delta), radiance, albedo, specularColor);
    }
    // Добавляем прожекторы с учётом направления и границ конуса.
    for (uint i = 0; i < scene.lightCounts.y; ++i) {
        vec3 delta = spots[i].position.xyz - worldPosition;
        vec3 L = safeNormalize(delta);
        float cosine = dot(-L, spots[i].directionInner.xyz);
        float inner = spots[i].directionInner.w, outer = spots[i].outer.x;
        // Equal angles deliberately give a hard edge, without dividing by zero.
        // Между двумя углами граница мягкая; при равных углах — резкая.
        float cone = inner > outer ? smoothstep(outer, inner, cosine) : step(outer, cosine);
        float distanceSquared = max(dot(delta, delta), 0.01);
        vec3 radiance = spots[i].colorIntensity.rgb * spots[i].colorIntensity.w * cone / distanceSquared;
        float spotVisibility = 1.0;
        if (shadow.options.y == i + 1u && cone > 0.0 && spots[i].colorIntensity.w > 0.0)
            spotVisibility = lightVisibility(spotShadowMap, shadow.lightViewProjection[1]);
        color += spotVisibility * blinnPhong(N, V, L, radiance, albedo, specularColor);
    }
    // Свечение складывается с освещением отдельно.
    color += texture(emissiveMap, surfaceUv).rgb;
    // Ограничиваем RGB и применяем гамма-коррекцию перед показом.
    outColor = vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
