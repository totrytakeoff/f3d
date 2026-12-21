"""Decode a part or a Parasolid transmit into a B-rep model."""

from __future__ import annotations

from pathlib import Path
from xml.etree import ElementTree

from .container import open_container
from .parasolid import BINARY_MAGIC, TEXT_PREAMBLE, is_partition_stream, main_partition, read_transmit
from .xt import text as xt_text
from .xt.binary import parse_nodes
from .xt.model import Model, build
from .xt.schema import Schema, SchemaError, resolve_schemas

DEFAULT_SCHEMA_ROOT = Path(__file__).resolve().parents[2] / "schemas"


class LoadError(Exception):
    pass


def _schemas(transmit, root: Path) -> tuple[Schema, Schema | None]:
    try:
        return resolve_schemas(root, transmit.base_schema, transmit.schema_key)
    except SchemaError as missing:
        raise LoadError(f"{missing} — see README.md") from missing


def load_model(path: str | Path, *, schema_root: Path | None = None,
               configuration: str = "") -> Model:
    """Decode a .SLDPRT, .x_t or .x_b into a model."""
    root = schema_root or DEFAULT_SCHEMA_ROOT
    path = Path(path)
    with path.open("rb") as source:
        head = source.read(20)
    if head[:2] == BINARY_MAGIC or head.startswith(TEXT_PREAMBLE[:20]):
        transmit = read_transmit(path.read_bytes())
        base, current = _schemas(transmit, root)
        if transmit.form == "text":
            nodes = xt_text.parse_nodes(
                transmit.data[transmit.body_offset :].decode("latin-1"),
                base,
                current=current,
            )
        else:
            nodes, _ = parse_nodes(
                transmit.data, transmit.body_offset, base, current=current
            )
        return build(nodes)

    if configuration:
        features = "swXmlContents/Features"
        container = open_container(path, lambda name: name == features or is_partition_stream(name))
        metadata = container.get(features)
        if metadata is None:
            raise LoadError(f"{path.name}: no saved configuration metadata for {configuration}")
        ids = {entry.get("swID") for entry in ElementTree.fromstring(metadata.data).iter()
               if entry.tag.rsplit("}", 1)[-1] == "swConfiguration"
               and (entry.get("swName") or "").casefold() == configuration.casefold()}
        if len(ids) != 1:
            raise LoadError(f"{path.name}: configuration {configuration!r} could not be identified")
        stream = f"Config-{ids.pop()}-Partition"
        container.blobs = [b for b in container.blobs if b.name.rsplit("/", 1)[-1] == stream]
    else:
        container = open_container(path, is_partition_stream)
    transmit = main_partition(container)
    if transmit is None and not configuration and container.kind == "cfb":
        from .local_body import load_local_body
        local = open_container(path, lambda name: name.endswith("-FeatureBodies/LocalBodies"))
        if len(local.blobs) == 1:
            return load_local_body(local.blobs[0].data)
    if transmit is None:
        raise LoadError(f"{path}: no Parasolid partition found")
    base, current = _schemas(transmit, root)
    nodes, _ = parse_nodes(
        transmit.data, transmit.body_offset, base, current=current
    )
    model = build(nodes)
    model.from_partition = True
    return model
