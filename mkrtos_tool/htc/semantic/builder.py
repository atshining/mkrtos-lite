#!/usr/bin/env python3
# -*- coding: utf-8 -*-

"""
HTC Semantic Builder - Semantic tree construction for Hardware Tree Compiler.

Resolves parsed syntax nodes into canonical paths, labels, status state, and
backend-ready semantic node records.

@copyright (c) 2024-2026, MacRsh

@license SPDX-License-Identifier: Apache-2.0
"""

from ..common import ArrayMode, ArrayValue, Diagnostics, ErrorCode, \
    NodeDecl, OverlayNode, PropertyDecl, RootNode, SourceSpan, \
    STATUS_DISABLED, STATUS_OKAY, VALID_STATUS_VALUES, StringValue, \
    ValueExpr, parse_priority_status
from dataclasses import dataclass, field
from collections import OrderedDict


@dataclass(frozen=True)
class NodeProperty:
    """Semantic property record copied from syntax into one hardware node."""

    name: str
    value: ValueExpr
    span: SourceSpan | None


@dataclass
class HardNode:
    """A hardware node after path resolution and effective status calculation."""

    path: str
    name: str
    label: str | None
    address: str | None
    declared_status: str
    effective_status: str
    span: SourceSpan | None
    parent_path: str | None = None
    compatible: list[str] = field(default_factory=list)
    properties: list[NodeProperty] = field(default_factory=list)
    children: list[str] = field(default_factory=list)


@dataclass
class HardTree:
    """Semantic IR consumed by validation and backend stages."""

    nodes_by_path: "OrderedDict[str, HardNode]" = field(
        default_factory=OrderedDict)
    labels: dict[str, str] = field(default_factory=dict)
    aliases: dict[str, str] = field(default_factory=dict)

    @property
    def nodes(self) -> list[HardNode]:
        return list(self.nodes_by_path.values())


class SemanticBuilder:
    """Builds the semantic hardware tree from parsed roots."""

    PROP_COMPATIBLE = "compatible"
    PROP_STATUS = "status"
    STATUS_OKAY = STATUS_OKAY
    STATUS_DISABLED = STATUS_DISABLED
    VALID_STATUS_VALUES = VALID_STATUS_VALUES

    def __init__(self, diagnostics: Diagnostics) -> None:
        """Initialize the semantic builder with a shared diagnostic sink."""
        self.diagnostics = diagnostics

    def build(self, roots: list[RootNode]) -> HardTree:
        """Merge parsed roots into one semantic hardware tree."""
        # The semantic stage merges multiple parsed roots into one logical tree
        tree = HardTree()
        for root in roots:
            self._merge_root(root, tree)

        root_status = tree.nodes_by_path["/"].effective_status
        for root in roots:
            for child in root.children:
                self._add_node(child, tree, parent_path="/",
                               parent_status=root_status)

        # Apply overlay/extend blocks after all nodes are built
        for root in roots:
            self._apply_overlays(tree, root.overlays)

        return tree

    def _merge_root(self, root: RootNode, tree: HardTree) -> None:
        """Add or merge the logical root node into the semantic tree."""
        node = NodeDecl(name="root", properties=root.properties,
                        span=root.span)
        self._verify_unique_properties(node)
        declared_status = self._get_status(node)

        if "/" not in tree.nodes_by_path:
            tree.nodes_by_path["/"] = HardNode(
                path="/",
                name=node.name,
                label=None,
                address=None,
                declared_status=declared_status,
                effective_status=declared_status,
                span=root.span,
                parent_path=None,
                compatible=self._extract_compatible("/", node),
                properties=self._copy_properties(root.properties),
            )
            return

        hard_node = tree.nodes_by_path["/"]
        self._verify_merge_properties(hard_node, root.properties)
        hard_node.properties.extend(self._copy_properties(root.properties))
        hard_node.compatible.extend(self._extract_compatible("/", node))
        if hard_node.declared_status == self.STATUS_OKAY:
            hard_node.declared_status = declared_status
            hard_node.effective_status = declared_status

    def _add_node(
            self,
            node: NodeDecl,
            tree: HardTree,
            parent_path: str | None,
            parent_status: str,
    ) -> None:
        """Add one syntax node and all descendants into the semantic tree."""
        # Paths are canonical identifiers in the semantic IR
        segment = self._path_segment(node)
        path = f"/{segment}" if parent_path in (None, "/") else \
            f"{parent_path}/{segment}"

        # Duplicate nodes are detected by canonical path
        if path in tree.nodes_by_path:
            self._error_at(ErrorCode.DUPLICATE_NODE,
                           f"duplicate node path: {path}", node.span)
            return

        # Effective status is inherited from the parent when disabled
        self._verify_unique_properties(node)
        declared_status = self._get_status(node)
        if parent_status == self.STATUS_DISABLED:
            if declared_status != self.STATUS_DISABLED:
                self._warn_at(
                    ErrorCode.CHILD_OF_DISABLED_NODE,
                    f"node '{path}' inherits disabled status from its parent",
                    node.span,
                )
            effective_status = self.STATUS_DISABLED
        else:
            effective_status = declared_status

        # Add the semantic hardware node record
        hard_node = HardNode(
            path=path,
            name=node.name,
            label=node.label,
            address=node.address,
            declared_status=declared_status,
            effective_status=effective_status,
            span=node.span,
            parent_path=parent_path,
            compatible=self._extract_compatible(path, node),
            properties=self._copy_properties(node.properties),
        )
        tree.nodes_by_path[path] = hard_node

        # Link the node back into its parent list when applicable
        if parent_path is not None and parent_path in tree.nodes_by_path:
            tree.nodes_by_path[parent_path].children.append(path)

        # Labels populate a second symbol table for later reference lookup
        if node.label:
            existing = tree.labels.get(node.label)
            if existing is not None:
                self._error_at(ErrorCode.DUPLICATE_LABEL,
                               f"duplicate label: {node.label}", node.span)
            else:
                tree.labels[node.label] = path

        # Add children after the parent is visible in the tree
        for child in node.children:
            self._add_node(child, tree, parent_path=hard_node.path,
                           parent_status=hard_node.effective_status)

    @staticmethod
    def _path_segment(node: NodeDecl) -> str:
        """Return the canonical path segment for one syntax node."""
        if node.address is None:
            return node.name
        return f"{node.name}@{node.address}"

    @staticmethod
    def _copy_properties(properties: list[PropertyDecl]) -> list[NodeProperty]:
        """Copy syntax properties into semantic property records."""
        return [NodeProperty(prop.name, prop.value, prop.span) for prop in
                properties]

    def _verify_unique_properties(self, node: NodeDecl) -> None:
        """Report duplicate properties before semantic lookups pick one."""
        seen: set[str] = set()
        for prop in node.properties:
            if prop.name in seen:
                self._error_at(ErrorCode.INVALID_PROPERTY,
                               f"duplicate property: {prop.name}", prop.span)
                continue
            seen.add(prop.name)

    def _verify_merge_properties(self, node: HardNode,
                                 properties: list[PropertyDecl]) -> None:
        """Report duplicate properties when merging syntax into a node."""
        seen = {prop.name for prop in node.properties}
        for prop in properties:
            if prop.name not in seen:
                seen.add(prop.name)
                continue
            self._error_at(ErrorCode.INVALID_PROPERTY,
                           f"duplicate property: {prop.name}", prop.span)

    def _get_status(self, node: NodeDecl) -> str:
        """Get and validate the effective status string for a node."""
        prop = node.get_property(self.PROP_STATUS)
        if prop is None:
            return self.STATUS_OKAY

        # Status must be expressed as a string literal
        if not isinstance(prop.value, StringValue):
            self._error_at(ErrorCode.INVALID_STATUS,
                           f"{self.PROP_STATUS} must be a string literal",
                           prop.value.span or prop.span)
            return self.STATUS_OKAY
        value = prop.value.value

        # Fixed status keywords are accepted directly
        if value in self.VALID_STATUS_VALUES:
            return value

        # Priority statuses use the form `prio(n)`
        if value.startswith("prio(") and value.endswith(")"):
            try:
                priority = parse_priority_status(value)
            except ValueError:
                self._error_at(ErrorCode.INVALID_PRIO,
                               f"invalid priority status: '{value}'",
                               prop.value.span or prop.span)
                return self.STATUS_OKAY
            if priority is None:
                self._error_at(ErrorCode.INVALID_PRIO,
                               f"invalid priority status: '{value}'",
                               prop.value.span or prop.span)
                return self.STATUS_OKAY
            if priority < 0 or priority > 9:
                self._error_at(ErrorCode.INVALID_PRIO,
                               f"priority out of range in status: '{value}'",
                               prop.value.span or prop.span)
                return self.STATUS_OKAY
            return value

        # Unknown status
        self._error_at(ErrorCode.INVALID_STATUS, f"invalid status: '{value}'",
                       prop.value.span or prop.span)
        return self.STATUS_DISABLED

    def _get_status_value(self, prop: PropertyDecl) -> str | None:
        """Extract status from a PropertyDecl for overlay status updates."""
        if not isinstance(prop.value, StringValue):
            return None
        value = prop.value.value
        if value in self.VALID_STATUS_VALUES:
            return value
        if value.startswith("prio(") and value.endswith(")"):
            try:
                priority = parse_priority_status(value)
                if priority is not None and 0 <= priority <= 9:
                    return value
            except ValueError:
                pass
        return None

    def _extract_compatible(self, path: str, node: NodeDecl) -> list[str]:
        """Extract normalized compatible strings from a node property."""
        prop = node.get_property(self.PROP_COMPATIBLE)
        if prop is None:
            return []
        value = prop.value

        # Single-string compatible values are normalized into a list
        if isinstance(value, StringValue):
            return [value.value]

        # Array compatible values must contain only strings
        if isinstance(value, ArrayValue):
            # Only extended arrays are supported
            if value.mode != ArrayMode.EXPANDED:
                self._warn_at(
                    ErrorCode.INVALID_COMPATIBLE_VALUE,
                    f"node '{path}': compatible must use string literals or expanded string lists",
                    value.span or prop.span,
                )
                return []

            # String lists are normalized into a list
            compatibles: list[str] = []
            for element in value.elements:
                if not isinstance(element, StringValue):
                    self._warn_at(
                        ErrorCode.INVALID_COMPATIBLE_VALUE,
                        f"node '{path}': compatible entries must be strings",
                        element.span or prop.span,
                    )
                    return []
                compatibles.append(element.value)
            return compatibles

        # Unknown compatible value
        self._warn_at(
            ErrorCode.INVALID_COMPATIBLE_VALUE,
            f"node '{path}': compatible must be a string or string list",
            value.span or prop.span,
        )
        return []

    def _apply_overlays(self, tree: HardTree,
                        overlays: list[OverlayNode]) -> None:
        """Apply all overlay nodes to the target semantic tree."""
        for overlay in overlays:
            self._apply_one_overlay(tree, overlay)

    def _apply_one_overlay(self, tree: HardTree,
                           overlay: OverlayNode) -> None:
        """Resolve one overlay's target and merge its contents into the tree."""
        # Resolve target path
        if overlay.target_type == "label":
            target_path = tree.labels.get(overlay.target)
            if target_path is None:
                self._error_at(ErrorCode.UNDEFINED_OVERLAY_TARGET,
                               f"undefined overlay target label: "
                               f"&{overlay.target}",
                               overlay.span)
                return
        else:
            target_path = overlay.target

        node = tree.nodes_by_path.get(target_path)
        if node is None:
            self._error_at(ErrorCode.UNDEFINED_OVERLAY_TARGET,
                           f"overlay target not found: {target_path}",
                           overlay.span)
            return

        # Add new label alias for the target node when specified
        if overlay.new_label:
            if overlay.new_label in tree.labels:
                self._error_at(ErrorCode.DUPLICATE_LABEL,
                               f"duplicate label: {overlay.new_label}",
                               overlay.span)
            else:
                tree.labels[overlay.new_label] = target_path
                if node.label is None:
                    node.label = overlay.new_label

        # Delete specified properties (no error when absent)
        for prop_name in overlay.del_props:
            node.properties[:] = [p for p in node.properties
                                  if p.name != prop_name]

        # Delete specified child nodes by name (no error when absent)
        for child_name in overlay.del_nodes:
            for child_path in list(node.children):
                child_node = tree.nodes_by_path.get(child_path)
                if child_node is not None:
                    # Match name@address (Zephyr PROPNODENAME compat)
                    full_name = child_node.name
                    if child_node.address:
                        full_name = f"{full_name}@{child_node.address}"
                    if full_name == child_name:
                        node.children.remove(child_path)
                        break

        # Merge properties (overwrite existing, append new)
        for prop in overlay.properties:
            node.properties[:] = [p for p in node.properties
                                  if p.name != prop.name]
            node.properties.append(
                NodeProperty(prop.name, prop.value, prop.span))

            # Update effective_status when status is overridden by overlay
            if prop.name == self.PROP_STATUS:
                new_status = self._get_status_value(prop)
                if new_status is not None:
                    node.declared_status = new_status
                    node.effective_status = new_status

        # Merge children (recursive merge for existing, add for new)
        for child in overlay.children:
            self._merge_child(tree, node, child, target_path)

    def _merge_child(self, tree: HardTree, parent_node: HardNode,
                     child_decl: NodeDecl, parent_path: str) -> None:
        """Merge one overlay child into the target tree node, recursively."""
        segment = self._path_segment(child_decl)
        child_path = f"{parent_path}/{segment}"

        existing = tree.nodes_by_path.get(child_path)
        if existing is not None:
            # Recursively merge properties into existing node
            for prop in child_decl.properties:
                existing.properties[:] = [p for p in existing.properties
                                          if p.name != prop.name]
                existing.properties.append(
                    NodeProperty(prop.name, prop.value, prop.span))
            for sub_child in child_decl.children:
                self._merge_child(tree, existing, sub_child, child_path)
            if child_decl.label:
                if child_decl.label in tree.labels:
                    self._error_at(ErrorCode.DUPLICATE_LABEL,
                                   f"duplicate label: {child_decl.label}",
                                   child_decl.span)
                else:
                    tree.labels[child_decl.label] = child_path
            return

        # Add brand-new child node
        self._verify_unique_properties(child_decl)
        declared_status = self._get_status(child_decl)
        if parent_node.effective_status == self.STATUS_DISABLED:
            if declared_status != self.STATUS_DISABLED:
                self._warn_at(
                    ErrorCode.CHILD_OF_DISABLED_NODE,
                    f"node '{child_path}' inherits disabled status "
                    f"from its parent",
                    child_decl.span,
                )
            effective_status = self.STATUS_DISABLED
        else:
            effective_status = declared_status

        hard_node = HardNode(
            path=child_path,
            name=child_decl.name,
            label=child_decl.label,
            address=child_decl.address,
            declared_status=declared_status,
            effective_status=effective_status,
            span=child_decl.span,
            parent_path=parent_path,
            compatible=self._extract_compatible(child_path, child_decl),
            properties=self._copy_properties(child_decl.properties),
        )
        tree.nodes_by_path[child_path] = hard_node
        parent_node.children.append(child_path)

        if child_decl.label:
            if child_decl.label in tree.labels:
                self._error_at(ErrorCode.DUPLICATE_LABEL,
                               f"duplicate label: {child_decl.label}",
                               child_decl.span)
            else:
                tree.labels[child_decl.label] = child_path

        # Recursively add grandchildren
        for grandchild in child_decl.children:
            self._merge_child(tree, hard_node, grandchild, child_path)

    def _error_at(self, code: ErrorCode, message: str,
                  span: SourceSpan | None) -> None:
        """Emit a semantic error at a specific source span."""
        diagnostic = self.diagnostics.error(code, message)
        if span is not None:
            diagnostic.with_source_span(span)

    def _warn_at(self, code: ErrorCode, message: str,
                 span: SourceSpan | None) -> None:
        """Emit a semantic warning at a specific source span."""
        diagnostic = self.diagnostics.warning(code, message)
        if span is not None:
            diagnostic.with_source_span(span)
