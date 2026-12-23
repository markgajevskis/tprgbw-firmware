const block = document.querySelector(".highlight-yaml");
if (navigator.clipboard && block) {
  const button = document.createElement("button");
  button.type = "button";
  button.textContent = "Copy YAML";
  button.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText(block.querySelector("pre").textContent);
      button.textContent = "Copied";
    } catch {
      button.textContent = "Select the text to copy";
    }
    setTimeout(() => { button.textContent = "Copy YAML"; }, 2500);
  });
  block.prepend(button);
}
