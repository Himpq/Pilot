# Pilot Filters

[English](#contributing-filters) · [中文](#贡献滤镜)

## Contributing filters

Share your Creative Look filters through a [pull request](https://github.com/Himpq/Pilot/compare) or an [issue](https://github.com/Himpq/Pilot/issues/new). You can preview your filter in Pilot Manager. No sample photos are required.

Please include the following items.

- A filter name and short description
- The filter files and their configuration. See [Classic Neg.](classic-neg/) and its entry in [catalog.json](catalog.json) for an example.
- Your preferred credit or GitHub username

We’ll test submissions, credit each creator in the catalog and include accepted filters in a future Pilot Utils release.

By submitting a filter, you confirm that you have the right to distribute it and allow Pilot to include and redistribute it with attribution.

### Optional featured comparison

In a filter entry in [catalog.json](catalog.json), keep the standard `preview` paired with the catalog’s `basePreview`. Add an optional `featuredPreview` pair for a dedicated scene.

```json
{
  "preview": "classic-neg/preview.jpg",
  "featuredPreview": {
    "before": "classic-neg/scene-v1.jpg",
    "after": "classic-neg/look-v1.jpg",
    "photographer": "YourName",
    "license": "All Rights Reserved"
  }
}
```

Use your own photo or obtain permission for distribution with Pilot. Credit the photographer separately from the filter author. Both the thumbnail and enlarged preview show the photographer in the lower right. Enter the actual image license. For the shared comparison image, set `basePhotographer` and `baseLicense` at the catalog root.

Use two matching 960 × 540 JPEGs with the same crop. Label simulated results in the description. Paths are relative to `filters/`. Use ASCII letters, digits, hyphens, underscores and dots in filenames. When replacing cached images, use new filenames such as `scene-v2.jpg` and `look-v2.jpg`. Submit both images and the catalog change together. Include only images you may publish. Preview files stay outside the installable filter payload.

## 贡献滤镜

欢迎通过 [Pull Request](https://github.com/Himpq/Pilot/compare) 或 [Issue](https://github.com/Himpq/Pilot/issues/new) 分享你制作的创意外观滤镜！可以用 Pilot Manager 内置的滤镜模拟功能预览效果，无需提供实拍样张。

投稿时请附上以下内容。

- 滤镜名称和简短介绍
- 滤镜文件及对应配置，可参考 [Classic Neg.](classic-neg/) 和 [catalog.json](catalog.json) 中的同名条目
- 希望使用的署名或 GitHub 用户名

我们会测试投稿的滤镜，在滤镜目录中为作者署名，并将收录的滤镜随 Pilot Utils 后续版本一同发布。

提交即表示你拥有该滤镜的分发权，并同意 Pilot 在保留署名的情况下收录和再分发该滤镜。

### 可选的特色预览

在 [catalog.json](catalog.json) 的单个滤镜条目中，保留与顶层 `basePreview` 配套的 `preview`，供统一对比和旧版客户端使用。可以额外用 `featuredPreview` 指定专属场景的原图和效果图。

```json
{
  "preview": "classic-neg/preview.jpg",
  "featuredPreview": {
    "before": "classic-neg/scene-v1.jpg",
    "after": "classic-neg/look-v1.jpg",
    "photographer": "YourName",
    "license": "All Rights Reserved"
  }
}
```

优先使用自己拍摄的照片。使用他人作品时，请先取得随 Pilot 展示和分发的授权。`photographer` 填写摄影师署名，`license` 填写图片实际授权方式。摄影师署名显示在缩略图和放大图右下角，与滤镜作者分开。统一对比图使用目录顶层的 `basePhotographer` 和 `baseLicense`。

两张图建议使用相同裁切的 960 × 540 JPEG。模拟效果请在描述中注明。图片路径相对于 `filters/`，文件名使用英文字母、数字、短横线、下划线和点。更新图片时请更换文件名，例如 `scene-v2.jpg` 和 `look-v2.jpg`，避免客户端继续读取旧缓存。两张图片和目录修改请一起提交，确保拥有图片发布权。预览图无需打进滤镜安装包。
