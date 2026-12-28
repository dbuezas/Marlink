import { createSignal, type JSX, onCleanup } from "solid-js";

/** A button that asks once more: the first click turns its text into the question. */
export function Confirm(props: {
  question: string;
  class?: string;
  disabled?: boolean;
  onConfirm: () => void;
  children: JSX.Element;
}): JSX.Element {
  const [asking, setAsking] = createSignal(false);
  let timer: ReturnType<typeof setTimeout> | undefined;
  onCleanup(() => clearTimeout(timer));
  const click = () => {
    clearTimeout(timer);
    if (asking()) props.onConfirm();
    else timer = setTimeout(() => setAsking(false), 4000);
    setAsking(!asking());
  };
  return (
    <button
      class={props.class}
      classList={{ asking: asking() }}
      disabled={props.disabled}
      onClick={click}
    >
      {asking() ? props.question : props.children}
    </button>
  );
}
