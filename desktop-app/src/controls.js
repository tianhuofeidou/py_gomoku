// The desktop assistant opens from the context menu.
export function desktopPrompt(text) {
  return text.replace(/长按(?:住)?(?:小鲸|我)?/g, "右键点击小鲸")
    .replace(/轻点小鲸/g, "左键点击小鲸");
}
